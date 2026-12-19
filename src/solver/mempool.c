//-----------------------------------------------------------------------------
//  mempool.c
//
//  A simple fast memory allocation package.
//
//  By Steve Hill in Graphics Gems III, David Kirk (ed.),
//    Academic Press, Boston, MA, 1992
//
//  Modified by L. Rossman, 8/13/94.
//
//  AllocInit()     - create an alloc pool, returns the old pool handle
//  Alloc()         - allocate memory
//  AllocReset()    - reset the current pool
//  AllocSetPool()  - set the current pool
//  AllocFree()     - free the memory used by the current pool.
//-----------------------------------------------------------------------------


#include <limits.h>
#include <stdlib.h>
#include "mempool.h"

/*
**  ALLOC_BLOCK_SIZE - adjust this size to suit your installation - it
**  should be reasonably large otherwise you will be mallocing a lot.
*/

#define ALLOC_BLOCK_SIZE   64000       /*(62*1024)*/

/*
**  alloc_hdr_t - Header for each block of memory.
*/

typedef struct alloc_hdr_s
{
    struct alloc_hdr_s *next;   /* Next Block          */
    char               *block,  /* Start of block      */
                       *free,   /* Next free in block  */
                       *end;    /* block + block size  */
}  alloc_hdr_t;

/*
**  alloc_root_t - Header for the whole pool.
*/

typedef struct alloc_root_s
{
    alloc_hdr_t *first,    /* First header in pool */
                *current;  /* Current header       */
}  alloc_root_t;

/*
**  root - Pointer to the current pool.
*/

static alloc_root_t *root;


/*
**  AllocHdr()
**
**  Private routine to allocate a header and memory block.
*/

static alloc_hdr_t *AllocHdrSize(size_t blockSize);

static alloc_hdr_t * AllocHdrSize(size_t blockSize)
{
    alloc_hdr_t     *hdr;
    char            *block;

    if (blockSize == 0) return(NULL);
    block = (char *) malloc(blockSize);
    if (block == NULL) return(NULL);
    hdr   = (alloc_hdr_t *) malloc(sizeof(alloc_hdr_t));
    if (hdr == NULL)
    {
        free(block);
        return(NULL);
    }
    hdr->block = block;
    hdr->free  = block;
    hdr->next  = NULL;
    hdr->end   = block + blockSize;

    return(hdr);
}


/*
**  AllocInit()
**
**  Create a new memory pool with one block.
**  Returns pointer to the new pool.
*/

alloc_handle_t * AllocInit()
{
    alloc_root_t *newroot;

    newroot = (alloc_root_t *) calloc(1, sizeof(alloc_root_t));
    if (newroot == NULL)
    {
        root = NULL;
        return(NULL);
    }
    newroot->first = AllocHdrSize(ALLOC_BLOCK_SIZE);
    if (newroot->first == NULL)
    {
        free(newroot);
        root = NULL;
        return(NULL);
    }
    newroot->current = newroot->first;
    root = newroot;
    return((alloc_handle_t *) newroot);
}


/*
**  Alloc()
**
**  Use as a direct replacement for malloc().  Allocates
**  memory from the current pool.
*/

char * Alloc(long size)
{
    alloc_hdr_t  *hdr, *next, *newhdr;
    char         *ptr;
    size_t        aligned, blockSize;
    const long    align = 8;

    if (root == NULL || root->current == NULL) return(NULL);
    if (size <= 0 || size > LONG_MAX - (align - 1)) return(NULL);

    /* Align to 8 byte boundary. */
    aligned = (size_t)((size + (align - 1)) & ~(long)(align - 1));

    hdr = root->current;

    /* Check if the current block has enough remaining space. */
    if (aligned > (size_t)(hdr->end - hdr->free))
    {
        /* Re-use next block only if it is large enough. */
        next = hdr->next;
        if (next != NULL && aligned <= (size_t)(next->end - next->block))
        {
            next->free = next->block;
            root->current = next;
        }
        else
        {
            /* Extend the pool with a new block (dedicated if > default). */
            blockSize = (aligned > ALLOC_BLOCK_SIZE) ? aligned : ALLOC_BLOCK_SIZE;
            newhdr = AllocHdrSize(blockSize);
            if (newhdr == NULL) return(NULL);
            newhdr->next = next;
            hdr->next = newhdr;
            root->current = newhdr;
        }
        hdr = root->current;
    }

    ptr = hdr->free;
    hdr->free += aligned;

    /* Return pointer to allocated memory. */
    return(ptr);
}


/*
**  AllocSetPool()
**
**  Change the current pool.  Return the old pool.
*/

alloc_handle_t * AllocSetPool(alloc_handle_t *newpool)
{
    alloc_handle_t *old = (alloc_handle_t *) root;
    root = (alloc_root_t *) newpool;
    return(old);
}


/*
**  AllocReset()
**
**  Reset the current pool for re-use.  No memory is freed,
**  so this is very fast.
*/

void  AllocReset()
{
    if (root == NULL || root->first == NULL) return;
    root->current = root->first;
    root->current->free = root->current->block;
}


/*
**  AllocFreePool()
**
**  Free the memory used by the current pool.
**  Don't use where AllocReset() could be used.
*/

void  AllocFreePool()
{
    alloc_hdr_t  *tmp, *hdr;

    if (root == NULL) return;
    hdr = root->first;

    while (hdr != NULL)
    {
        tmp = hdr->next;
        free((char *) hdr->block);
        free((char *) hdr);
        hdr = tmp;
    }
    free((char *) root);
    root = NULL;
}
