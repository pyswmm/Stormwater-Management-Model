/******************************************************************************
**  MODULE:        MATHEXPR.C
**  PROJECT:       EPA SWMM5
**  DESCRIPTION:   Evaluates symbolic mathematical expression consisting
**                 of numbers, variable names, math functions & arithmetic
**                 operators.
**  AUTHORS:       L. Rossman, US EPA - NRMRL
**                 F. Shang, University of Cincinnati
**  VERSION:       5.2.2
**  LAST UPDATE:   09/02/2022
**  BUG FIXES:     Problems related to '^' operator (F. Shang, 09/02/2022)
******************************************************************************/
/*
**   Operand codes:
** 	   1 = (
** 	   2 = )
** 	   3 = +
** 	   4 = - (subtraction)
** 	   5 = *
** 	   6 = /
** 	   7 = number
** 	   8 = user-defined variable
** 	   9 = - (negative)
**	  10 = cos
**	  11 = sin
**	  12 = tan
**	  13 = cot
**	  14 = abs
**	  15 = sgn
**	  16 = sqrt
**	  17 = log
**	  18 = exp
**	  19 = asin
**	  20 = acos
**	  21 = atan
**	  22 = acot
**        23 = sinh
**	  24 = cosh
**	  25 = tanh
**	  26 = coth
**	  27 = log10
**        28 = step (x<=0 ? 0 : 1)
**	  31 = ^
******************************************************************************/
#define _CRT_SECURE_NO_DEPRECATE

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "mathexpr.h"

#define MAX_STACK_SIZE  1024
#define MAX_PARSE_DEPTH 256

//  Local declarations
//--------------------
//  Structure for binary tree representation of math expression
struct TreeNode
{
    int    opcode;                // operator code
    int    ivar;                  // variable index
    double fvalue;                // numerical value
    struct TreeNode *left;        // left sub-tree of tokenized formula
    struct TreeNode *right;       // right sub-tree of tokenized formula
};
typedef struct TreeNode ExprTree;

// Local variables
//----------------
static int    Err;
static int    Bc;
static int    ParseDepth;
static int    PrevLex, CurLex;
static int    Len, Pos;
static char   *S;
static char   Token[255];
static int    Ivar;
static double Fvalue;

// math function names
char *MathFunc[] =  {"COS", "SIN", "TAN", "COT", "ABS", "SGN",
                     "SQRT", "LOG", "EXP", "ASIN", "ACOS", "ATAN",
                     "ACOT", "SINH", "COSH", "TANH", "COTH", "LOG10",
                     "STEP", NULL};

// Local functions
//----------------
static int        sametext(char *, char *);
static int        isDigit(char);
static int        isLetter(char);
static void       getToken(void);
static int        getMathFunc(void);
static int        getVariable(void);
static int        getOperand(void);
static int        getLex(void);
static double     getNumber(void);
static ExprTree * newNode(void);
static ExprTree * getSingleOp(int *);
static ExprTree * getOp(int *);
static ExprTree * getTree(void);
static void       traverseTree(ExprTree *, MathExpr **);
static void       deleteTree(ExprTree *);

// Callback functions
static int    (*getVariableIndex) (char *); // return index of named variable

//=============================================================================

int  sametext(char *s1, char *s2)
/*
**  Purpose:
**    performs case insensitive comparison of two strings.
**
**  Input:
**    s1 = character string
**    s2 = character string.
**  
**  Returns:
**    1 if strings are the same, 0 otherwise.
*/
{
   int i;
   for (i = 0; toupper((unsigned char)s1[i]) == toupper((unsigned char)s2[i]); i++)
     if (s1[i] == '\0') return(1);
   return(0);
}

//=============================================================================

int isDigit(char c)
{
    if (c >= '1' && c <= '9') return 1;
    if (c == '0') return 1;
    return 0;
}

//=============================================================================

int isLetter(char c)
{
    if (c >= 'a' && c <= 'z') return 1;
    if (c >= 'A' && c <= 'Z') return 1;
    if (c == '_') return 1;
    return 0;
}

//=============================================================================

void getToken()
{
    int n = 0;
    Token[0] = '\0';
    while ( Pos < Len &&
        ( isLetter(S[Pos]) || isDigit(S[Pos]) ) )
    {
        if ( n < (int)sizeof(Token) - 1 ) Token[n++] = S[Pos];
        else Err = 1;
        Pos++;
    }
    Token[n] = '\0';
    Pos--;
}

//=============================================================================

int getMathFunc()
{
    int i = 0;
    while (MathFunc[i] != NULL)
    {
        if (sametext(MathFunc[i], Token)) return i+10;
        i++;
    }
    return(0);
}

//=============================================================================

int getVariable()
{
    if ( !getVariableIndex ) return 0;
    Ivar = getVariableIndex(Token);
    if (Ivar >= 0) return 8;
    return 0;
}

//=============================================================================

double getNumber()
{
    char sNumber[255];
    int  n = 0;
    int  errflag = 0;

    /* --- get whole number portion of number */
    while (Pos < Len && isDigit(S[Pos]))
    {
        if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = S[Pos];
        else errflag = 1;
        Pos++;
    }

    /* --- get fractional portion of number */
    if (Pos < Len)
    {
        if (S[Pos] == '.')
        {
            if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = '.';
            else errflag = 1;
            Pos++;
            while (Pos < Len && isDigit(S[Pos]))
            {
                if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = S[Pos];
                else errflag = 1;
                Pos++;
            }
        }

        /* --- get exponent */
        if (Pos < Len && (S[Pos] == 'e' || S[Pos] == 'E'))
        {
            if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = 'E';
            else errflag = 1;
            Pos++;
            if (Pos >= Len) errflag = 1;
            else
            {
                if (S[Pos] == '-' || S[Pos] == '+')
                {
                    if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = S[Pos];
                    else errflag = 1;
                    Pos++;
                }
                if (Pos >= Len || !isDigit(S[Pos])) errflag = 1;
                else while ( Pos < Len && isDigit(S[Pos]))
                {
                    if (n < (int)sizeof(sNumber) - 1) sNumber[n++] = S[Pos];
                    else errflag = 1;
                    Pos++;
                }
            }
        }
    }
    sNumber[n] = '\0';
    Pos--;
    if (errflag)
    {
        Err = 1;
        return 0.0;
    }
    else return atof(sNumber);
}

//=============================================================================

int getOperand()
{
    int code;
    switch(S[Pos])
    {
      case '(': code = 1;  break;
      case ')': code = 2;  break;
      case '+': code = 3;  break;
      case '-': code = 4;
        if (Pos < Len-1 &&
            isDigit(S[Pos+1]) &&
            (CurLex <= 6 || CurLex == 31))
        {
            Pos++;
            Fvalue = -getNumber();
            code = 7;
        }
        break;
      case '*': code = 5;  break;
      case '/': code = 6;  break;
      case '^': code = 31; break;
      default:  code = 0;
    }
    return code;
}

//=============================================================================

int getLex()
{
    int n;

    /* --- skip spaces */
    while ( Pos < Len && S[Pos] == ' ' ) Pos++;
    if ( Pos >= Len ) return 0;

    /* --- check for operand */
    n = getOperand();

    /* --- check for function/variable/number */
    if ( n == 0 )
    {
        if ( isLetter(S[Pos]) )
        {
            getToken();
            if ( !Err )
            {
                n = getMathFunc();
                if ( n == 0 ) n = getVariable();
            }
        }
        else if ( S[Pos] == '.' || isDigit(S[Pos]) )
        {
            n = 7;
            Fvalue = getNumber();
        }
    }
    Pos++;
    PrevLex = CurLex;
    CurLex = n;
    return n;
}

//=============================================================================

ExprTree * newNode()
{
    ExprTree *node;
    node = (ExprTree *) malloc(sizeof(ExprTree));
    if (!node) Err = 2;
    else
    {
        node->opcode = 0;
        node->ivar   = -1;
        node->fvalue = 0.;
        node->left   = NULL;
        node->right  = NULL;
    }
    return node;
}

//=============================================================================

ExprTree * getSingleOp(int *lex)
{
    int opcode;
    ExprTree *left = NULL;
    ExprTree *node;

    if ( Err || ParseDepth >= MAX_PARSE_DEPTH )
    {
        if ( !Err ) Err = 1;
        return NULL;
    }
    ParseDepth++;

    /* --- open parenthesis, so continue to grow the tree */
    if ( *lex == 1 )
    {
        Bc++;
        left = getTree();
        if ( Err ) goto fail;
    }

    else
    {
        /* --- Error if not a singleton operand */
        if ( *lex < 7 || *lex == 9 || *lex > 30)
        {
            Err = 1;
            goto fail;
        }

        opcode = *lex;

        /* --- simple number or variable name */
        if ( *lex == 7 || *lex == 8 )
        {
            left = newNode();
            if ( !left ) goto fail;
            left->opcode = opcode;
            if ( *lex == 7 ) left->fvalue = Fvalue;
            if ( *lex == 8 ) left->ivar = Ivar;
        }

        /* --- function which must have a '(' after it */
        else
        {
            *lex = getLex();
            if ( Err || *lex != 1 )
            {
                Err = 1;
                goto fail;
            }
            Bc++;
            left = newNode();
            if ( !left ) goto fail;
            left->opcode = opcode;
            left->left = getTree();
            if ( Err ) goto fail;
        }
    }
    *lex = getLex();
    if ( Err ) goto fail;

    /* --- exponentiation */
    if (*lex == 31)
    {
        node = newNode();
        if ( !node ) goto fail;
        node->left = left;
        node->opcode = *lex;
        left = node;
        *lex = getLex();
        if ( Err ) goto fail;
        node->right = getSingleOp(lex);
        if ( Err ) goto fail;
    }
    ParseDepth--;
    return left;

fail:
    deleteTree(left);
    ParseDepth--;
    return NULL;
}

//=============================================================================

ExprTree * getOp(int *lex)
{
    int opcode;
    ExprTree *left = NULL;
    ExprTree *right = NULL;
    ExprTree *node;
    int neg = 0;

    *lex = getLex();
    if ( Err ) return NULL;
    if (PrevLex == 0 || PrevLex == 1)
    {
        if ( *lex == 4 )
        {
            neg = 1;
            *lex = getLex();
            if ( Err ) return NULL;
        }
        else if ( *lex == 3 )
        {
            *lex = getLex();
            if ( Err ) return NULL;
        }
    }
    left = getSingleOp(lex);
    if ( Err ) goto fail;
    while ( *lex == 5 || *lex == 6)
    {
        opcode = *lex;
        *lex = getLex();
        if ( Err ) goto fail;
        right = getSingleOp(lex);
        if ( Err )
        {
            deleteTree(right);
            goto fail;
        }
        node = newNode();
        if ( !node )
        {
            deleteTree(right);
            goto fail;
        }
        node->left = left;
        node->right = right;
        node->opcode = opcode;
        left = node;
    }
    if ( neg )
    {
        node = newNode();
        if ( !node ) goto fail;
        node->left = left;
        node->right = NULL;
        node->opcode = 9;
        left = node;
    }
    return left;

fail:
    deleteTree(left);
    return NULL;
}

//=============================================================================

ExprTree * getTree()
{
    int      lex;
    int      opcode;
    ExprTree *left = NULL;
    ExprTree *right = NULL;
    ExprTree *node;

    if ( Err || ParseDepth >= MAX_PARSE_DEPTH )
    {
        if ( !Err ) Err = 1;
        return NULL;
    }
    ParseDepth++;

    left = getOp(&lex);
    if ( Err ) goto fail;
    for (;;)
    {
        if ( lex == 0 || lex == 2 )
        {
            if ( lex == 2 ) Bc--;
            break;
        }

        if (lex != 3 && lex != 4 )
        {
            Err = 1;
            break;
        }

        opcode = lex;
        right = getOp(&lex);
        if ( Err )
        {
            deleteTree(right);
            break;
        }
        node = newNode();
        if ( !node )
        {
            deleteTree(right);
            break;
        }
        node->left = left;
        node->right = right;
        node->opcode = opcode;
        left = node;
    }
    if ( Err ) goto fail;
    ParseDepth--;
    return left;

fail:
    deleteTree(left);
    ParseDepth--;
    return NULL;
}

//=============================================================================

void traverseTree(ExprTree *tree, MathExpr **expr)
// Converts binary tree to linked list (postfix format)
{
    ExprTree **stack = NULL;
    ExprTree *cur = tree;
    ExprTree *lastVisited = NULL;
    size_t cap = 0;
    size_t top = 0;

    while ( cur != NULL || top > 0 )
    {
        if ( cur != NULL )
        {
            if ( top == cap )
            {
                size_t newCap = (cap == 0) ? 64 : cap * 2;
                ExprTree **tmp = (ExprTree **) realloc(stack, newCap * sizeof(ExprTree *));
                if ( !tmp )
                {
                    Err = 2;
                    break;
                }
                stack = tmp;
                cap = newCap;
            }
            stack[top++] = cur;
            cur = cur->left;
        }
        else
        {
            ExprTree *peek = stack[top - 1];
            if ( peek->right != NULL && lastVisited != peek->right )
            {
                cur = peek->right;
            }
            else
            {
                MathExpr *node = (MathExpr *) malloc(sizeof(MathExpr));
                if ( !node )
                {
                    Err = 2;
                    break;
                }
                node->fvalue = peek->fvalue;
                node->opcode = peek->opcode;
                node->ivar = peek->ivar;
                node->next = NULL;
                node->prev = (*expr);
                if ( *expr ) (*expr)->next = node;
                (*expr) = node;
                lastVisited = peek;
                top--;
            }
        }
    }
    free(stack);
}

//=============================================================================

void deleteTree(ExprTree *tree)
{
    while ( tree != NULL )
    {
        if ( tree->left != NULL )
        {
            ExprTree *left = tree->left;
            tree->left = left->right;
            left->right = tree;
            tree = left;
        }
        else
        {
            ExprTree *right = tree->right;
            free(tree);
            tree = right;
        }
    }
}

//=============================================================================

// Turn on "precise" floating point option
#pragma float_control(precise, on, push)

double mathexpr_eval(MathExpr *expr, double (*getVariableValue) (int))
//  Mathematica expression evaluation using a stack
{
    
// --- Note: the ExprStack array must be declared locally and not globally
//     since this function can be called recursively.

    double ExprStack[MAX_STACK_SIZE];
    MathExpr *node = expr;
    double r1, r2;
    int stackindex = 0;
    
    ExprStack[0] = 0.0;
    while(node != NULL && stackindex >= 0)
    {
	if (node->opcode >= 9 && node->opcode <= 28 && stackindex < 1) return 0.0;
	switch (node->opcode)
	{
	    case 3:
		if (stackindex < 2) return 0.0;
 		r1 = ExprStack[stackindex];
		stackindex--;
		r2 = ExprStack[stackindex];
		ExprStack[stackindex] = r2 + r1;
		break;

            case 4:  
		if (stackindex < 2) return 0.0;
                r1 = ExprStack[stackindex];
		stackindex--;
		r2 = ExprStack[stackindex];
		ExprStack[stackindex] = r2 - r1;
		break;

            case 5:  
		if (stackindex < 2) return 0.0;
                r1 = ExprStack[stackindex];
		stackindex--;
		r2 = ExprStack[stackindex];
		ExprStack[stackindex] = r2 * r1;
		break;

            case 6:  
		if (stackindex < 2) return 0.0;
		r1 = ExprStack[stackindex];
		stackindex--;
                r2 = ExprStack[stackindex];
		if (r1 == 0.0) ExprStack[stackindex] = 0.0;
		else ExprStack[stackindex] = r2 / r1;
		break;				

            case 7:  
		if (stackindex + 1 >= MAX_STACK_SIZE) return 0.0;
		stackindex++;
		ExprStack[stackindex] = node->fvalue;
		break;

            case 8:
                if (getVariableValue != NULL)
                {
                    r1 = getVariableValue(node->ivar);
                }
                else r1 = 0.0;
		if (stackindex + 1 >= MAX_STACK_SIZE) return 0.0;
		stackindex++;
                ExprStack[stackindex] = r1;
		break;

            case 9: 
		ExprStack[stackindex] = -ExprStack[stackindex];
		break;

            case 10: 
		r1 = ExprStack[stackindex];
		r2 = cos(r1);
		ExprStack[stackindex] = r2;
		break;

            case 11: 
		r1 = ExprStack[stackindex];
		r2 = sin(r1);
		ExprStack[stackindex] = r2;
		break;

            case 12: 
		r1 = ExprStack[stackindex];
		r2 = tan(r1);
		ExprStack[stackindex] = r2;
		break;

            case 13: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 == 0.0) r2 = 0.0;
		else
		{
		    double t = tan(r1);
		    r2 = (t == 0.0 || !isfinite(t)) ? 0.0 : 1.0 / t;
		}
		ExprStack[stackindex] = r2;
		break;

            case 14: 
		r1 = ExprStack[stackindex];
		r2 = fabs( r1 );       
		ExprStack[stackindex] = r2;
		break;

            case 15: 
		r1 = ExprStack[stackindex];
		if (r1 < 0.0) r2 = -1.0;
		else if (r1 > 0.0) r2 = 1.0;
		else r2 = 0.0;
		ExprStack[stackindex] = r2;
		break;

            case 16: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 < 0.0) r2 = 0.0;
		else r2 = sqrt( r1 );     
		ExprStack[stackindex] = r2;
		break;

            case 17: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 <= 0.0) r2 = 0.0;
		else r2 = log(r1);
		ExprStack[stackindex] = r2;
		break;

            case 18: 
		r1 = ExprStack[stackindex];
		r2 = exp(r1);
		ExprStack[stackindex] = r2;
		break;

            case 19: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 < -1.0 || r1 > 1.0) r2 = 0.0;
		else r2 = asin( r1 );
		ExprStack[stackindex] = r2;
		break;

            case 20: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 < -1.0 || r1 > 1.0) r2 = 0.0;
		else r2 = acos( r1 );      
		ExprStack[stackindex] = r2;
		break;

            case 21: 
		r1 = ExprStack[stackindex];
		r2 = atan( r1 );      
		ExprStack[stackindex] = r2;
		break;

            case 22: 
		r1 = ExprStack[stackindex];
		r2 = 1.57079632679489661923 - atan(r1);  
		ExprStack[stackindex] = r2;
		break;

            case 23:
		r1 = ExprStack[stackindex];
		r2 = (exp(r1)-exp(-r1))/2.0;
		ExprStack[stackindex] = r2;
		break;

            case 24: 
		r1 = ExprStack[stackindex];
		r2 = (exp(r1)+exp(-r1))/2.0;
		ExprStack[stackindex] = r2;
		break;

            case 25: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1)) r2 = 0.0;
		else if (r1 > 20.0) r2 = 1.0;
		else if (r1 < -20.0) r2 = -1.0;
		else r2 = (exp(r1)-exp(-r1))/(exp(r1)+exp(-r1));
		ExprStack[stackindex] = r2;
		break;

            case 26: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 == 0.0) r2 = 0.0;
		else if (r1 > 20.0) r2 = 1.0;
		else if (r1 < -20.0) r2 = -1.0;
		else
		{
		    double e1 = exp(r1);
		    double e2 = exp(-r1);
		    double denom = e1 - e2;
		    r2 = (denom == 0.0) ? 0.0 : (e1 + e2) / denom;
		}
		ExprStack[stackindex] = r2;
		break;

            case 27: 
		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 <= 0.0) r2 = 0.0;
		else r2 = log10( r1 );     
		ExprStack[stackindex] = r2;
		break;

            case 28:
 		r1 = ExprStack[stackindex];
		if (!isfinite(r1) || r1 <= 0.0) r2 = 0.0;
		else           r2 = 1.0;
		ExprStack[stackindex] = r2;
		break;
               
            case 31: 
		if (stackindex < 2) return 0.0;
		r1 = ExprStack[stackindex];
                stackindex--;
                r2 = ExprStack[stackindex];
		if (r2 <= 0.0) r2 = 0.0;
		else r2 = pow(r2, r1);
		ExprStack[stackindex] = r2;
		break;
        }
        node = node->next;
    }
    if (stackindex >= 0)
        r1 = ExprStack[stackindex];
    else
        r1 = 0.0;

    // Set result to 0 if it is NaN or infinite due to an illegal math op
    if ( !isfinite(r1) ) r1 = 0.0;

    return r1;
}

// Turn off "precise" floating point option
#pragma float_control(pop)

//=============================================================================

void mathexpr_delete(MathExpr *expr)
{
    MathExpr *next;
    while (expr)
    {
        next = expr->next;
        free(expr);
        expr = next;
    }
}

//=============================================================================

MathExpr * mathexpr_create(char *formula, int (*getVar) (char *))
{
    ExprTree *tree;
    MathExpr *expr = NULL;
    MathExpr *result = NULL;
    size_t len;
    if (formula == NULL) return NULL;
    len = strlen(formula);
    if (len > INT_MAX) return NULL;
    getVariableIndex = getVar;
    Err = 0;
    ParseDepth = 0;
    PrevLex = 0;
    CurLex = 0;
    S = formula;
    Len = (int)len;
    Pos = 0;
    Bc = 0;
    tree = getTree();
    if (Bc == 0 && Err == 0)
    {
        traverseTree(tree, &expr);
        while (expr)
        {
            result = expr;
            expr = expr->prev;
        }
        if (Err != 0)
        {
            mathexpr_delete(result);
            result = NULL;
        }
    }
    deleteTree(tree);
    return result;
}
