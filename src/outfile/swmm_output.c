/*
 * swmm_output.c - SWMM Output API
 *
 *      Author: Colleen Barr
 *           US EPA - ORD/NHEERL
 *
 *      Modified by: Michael E. Tryby,
 *                   Bryant McDonnell
 *
 */


#define _CRT_SECURE_NO_DEPRECATE

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "errormanager.h"
#include "messages.h"

#include "swmm_output.h"
#include "shared/datetime.h"

// NOTE: These depend on machine data model and may change when porting
// F_OFF Must be a 8 byte / 64 bit integer for large file support
#ifdef _WIN32    // Windows (32-bit and 64-bit)
  #define F_OFF __int64
#else    // Other platforms
  #define F_OFF off_t
#endif

#define INT4 int      // Must be a 4 byte / 32 bit integer type
#define REAL4 float   // Must be a 4 byte / 32 bit real type

#define RECORDSIZE 4  // Memory alignment 4 byte word size for both int and real
#define DATESIZE 8    // Dates are stored as 8 byte word size

#define NELEMENTTYPES 5    // Number of element types
#define MEMCHECK(x) (((x) == NULL) ? 414 : 0)


struct IDentry {
    char* IDname;
    int   length;
};
typedef struct IDentry idEntry;

//-----------------------------------------------------------------------------
//  Shared variables
//-----------------------------------------------------------------------------

typedef struct Handle {
    char  name[MAXFILENAME + 1];    // file path/name
    FILE* file;                     // FILE structure pointer

    struct IDentry* elementNames;    // array of pointers to element names

    long Nperiods;     // number of reporting periods
    int  FlowUnits;    // flow units code

    int Nsubcatch;    // number of subcatchments
    int Nnodes;       // number of drainage system nodes
    int Nlinks;       // number of drainage system links
    int Npolluts;     // number of pollutants tracked

    int SubcatchVars;    // number of subcatch reporting variables
    int NodeVars;        // number of node reporting variables
    int LinkVars;        // number of link reporting variables
    int SysVars;         // number of system reporting variables

    double StartDate;     // start date of simulation
    int    ReportStep;    // reporting time step (seconds)

    F_OFF IDPos;             // file position where object ID names start
    F_OFF ObjPropPos;        // file position where object properties start
    F_OFF ResultsPos;        // file position where results start
    F_OFF BytesPerPeriod;    // bytes used for results in each period

    error_handle_t* error_handle;
} data_t, *SMO_Handle;


//-----------------------------------------------------------------------------
//   Local functions
//-----------------------------------------------------------------------------
void errorLookup(int errcode, char *errmsg, int length);
int  validateFile(data_t *p_data, F_OFF *fileSize);
int  initElementNames(data_t *p_data);
static void freeElementNames(data_t *p_data);
static void resetHandleData(data_t *p_data);
static int safe_add_i64(int64_t a, int64_t b, int64_t *out);
static int safe_mul_i64(int64_t a, int64_t b, int64_t *out);
static int offset_fits_foff(int64_t v);
static int calcResultOffset(const data_t *p_data, int timeIndex,
                            int64_t elementWordOffset, F_OFF *outOffset);

int getTimeValue(data_t *p_data, int timeIndex, double *outValue);
int getSubcatchValue(data_t *p_data, int timeIndex, int subcatchIndex, SMO_subcatchAttribute attr, float *outValue);
int getNodeValue(data_t *p_data, int timeIndex, int nodeIndex, SMO_nodeAttribute attr, float *outValue);
int getLinkValue(data_t *p_data, int timeIndex, int linkIndex, SMO_linkAttribute attr, float *outValue);
int getSystemValue(data_t *p_data, int timeIndex, SMO_systemAttribute attr, float *outValue);

int   _fopen(FILE **f, const char *name, const char *mode);
int   _fseek(FILE *stream, F_OFF offset, int whence);
F_OFF _ftell(FILE *stream);

float *newFloatArray(int n);
int   *newIntArray(int n);
char  *newCharArray(int n);

int EXPORT_OUT_API SMO_init(SMO_Handle *p_handle)
//  Purpose: Initialized pointer for the opaque SMO_Handle.
//
//  Returns: Error code 0 on success, -1 on failure
//
//  Note: The existence of this function has been carefully considered.
//   Don't change it.
//
{
    int     errorcode = 0;
    data_t *priv_data;

    if (p_handle == NULL)
        return -1;

    // Allocate memory for private data
    priv_data = (data_t *)calloc(1, sizeof(data_t));

    if (priv_data != NULL) {
        priv_data->error_handle = new_errormanager(&errorLookup);
        if (priv_data->error_handle == NULL) {
            free(priv_data);
            return -1;
        }
        *p_handle = priv_data;
    }
    else
        errorcode = -1;

    // TODO: Need to handle errors during initialization better.
    return errorcode;
}

int EXPORT_OUT_API SMO_close(SMO_Handle p_handle)

//
//   Purpose: Clean up after and close Output API
//
{
    data_t *p_data;
    int errorcode = 0;

    p_data = (data_t *)p_handle;

    if (p_data == NULL)
        errorcode = -1;

    else {
        freeElementNames(p_data);

        dst_errormanager(p_data->error_handle);

        if (p_data->file != NULL)
            fclose(p_data->file);

        free(p_data);
    }

    return errorcode;
}

int EXPORT_OUT_API SMO_open(SMO_Handle p_handle, const char *path)
//
//  Purpose: Open the output binary file and read the header.
//
{
    int     err, errorcode = 0;
    F_OFF   fileSize = 0;
    int64_t subProp = 0, nodeProp = 0, linkProp = 0, offset64 = 0;
    int64_t skip64 = 0, cur64 = 0, totalElems = 0;
    int64_t subWords = 0, nodeWords = 0, linkWords = 0, totalWords = 0, bpp = 0;
    INT4    nsub = 0, nnode = 0, nlink = 0, npoll = 0;
    INT4    subVars = 0, nodeVars = 0, linkVars = 0, sysVars = 0, reportStep = 0;
    double  startDate = 0.0;

    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL)
        return -1;

    resetHandleData(p_data);
    clear_error(p_data->error_handle);

    if (path == NULL)
        errorcode = 434;
    else {
        strncpy(p_data->name, path, MAXFILENAME);
        p_data->name[MAXFILENAME] = '\0';

        // Attempt to open binary output file for reading only
        if ((_fopen(&(p_data->file), path, "rb")) != 0)
            errorcode = 434;

// PYSWMM EDIT ################################################################
        // Only validate if file was opened successfully
        if (errorcode == 0) {
            if ((err = validateFile(p_data, &fileSize)) != 0)
                errorcode = err;

            // If a warning is encountered read file header
            if (errorcode < 400) {
                // --- otherwise read additional parameters from start of file
                if (_fseek(p_data->file, 3 * (F_OFF)RECORDSIZE, SEEK_SET) != 0 ||
                    fread(&nsub, RECORDSIZE, 1, p_data->file) != 1 ||
                    fread(&nnode, RECORDSIZE, 1, p_data->file) != 1 ||
                    fread(&nlink, RECORDSIZE, 1, p_data->file) != 1 ||
                    fread(&npoll, RECORDSIZE, 1, p_data->file) != 1) {
                    errorcode = 435;
                }
                else if (nsub < 0 || nnode < 0 || nlink < 0 || npoll < 0 ||
                         !safe_add_i64(nsub, nnode, &totalElems) ||
                         !safe_add_i64(totalElems, nlink, &totalElems) ||
                         !safe_add_i64(totalElems, npoll, &totalElems) ||
                         totalElems > INT_MAX) {
                    errorcode = 435;
                }
                else {
                    p_data->Nsubcatch = nsub;
                    p_data->Nnodes    = nnode;
                    p_data->Nlinks    = nlink;
                    p_data->Npolluts  = npoll;

                    // Compute offset for saved subcatch/node/link input values
                    if (!safe_mul_i64((int64_t)nsub + 2, RECORDSIZE, &subProp) ||
                        !safe_mul_i64(3 * (int64_t)nnode + 4, RECORDSIZE, &nodeProp) ||
                        !safe_mul_i64(5 * (int64_t)nlink + 6, RECORDSIZE, &linkProp) ||
                        !safe_add_i64(subProp, nodeProp, &offset64) ||
                        !safe_add_i64(offset64, linkProp, &offset64) ||
                        !safe_add_i64(offset64, (int64_t)p_data->ObjPropPos, &offset64) ||
                        !offset_fits_foff(offset64) ||
                        offset64 > (int64_t)fileSize) {
                        errorcode = 435;
                    }
                }

                // Read number & codes of computed variables
                if (errorcode < 400) {
                    if (_fseek(p_data->file, (F_OFF)offset64, SEEK_SET) != 0 ||
                        fread(&subVars, RECORDSIZE, 1, p_data->file) != 1 ||
                        subVars < 0) {
                        errorcode = 435;
                    }
                    else if (!safe_mul_i64(subVars, RECORDSIZE, &skip64) ||
                             (cur64 = (int64_t)_ftell(p_data->file)) < 0 ||
                             !safe_add_i64(cur64, skip64, &cur64) ||
                             !offset_fits_foff(cur64) ||
                             cur64 > (int64_t)fileSize ||
                             _fseek(p_data->file, (F_OFF)cur64, SEEK_SET) != 0 ||
                             fread(&nodeVars, RECORDSIZE, 1, p_data->file) != 1 ||
                             nodeVars < 0) {
                        errorcode = 435;
                    }
                    else if (!safe_mul_i64(nodeVars, RECORDSIZE, &skip64) ||
                             (cur64 = (int64_t)_ftell(p_data->file)) < 0 ||
                             !safe_add_i64(cur64, skip64, &cur64) ||
                             !offset_fits_foff(cur64) ||
                             cur64 > (int64_t)fileSize ||
                             _fseek(p_data->file, (F_OFF)cur64, SEEK_SET) != 0 ||
                             fread(&linkVars, RECORDSIZE, 1, p_data->file) != 1 ||
                             linkVars < 0) {
                        errorcode = 435;
                    }
                    else if (!safe_mul_i64(linkVars, RECORDSIZE, &skip64) ||
                             (cur64 = (int64_t)_ftell(p_data->file)) < 0 ||
                             !safe_add_i64(cur64, skip64, &cur64) ||
                             !offset_fits_foff(cur64) ||
                             cur64 > (int64_t)fileSize ||
                             _fseek(p_data->file, (F_OFF)cur64, SEEK_SET) != 0 ||
                             fread(&sysVars, RECORDSIZE, 1, p_data->file) != 1 ||
                             sysVars < 0) {
                        errorcode = 435;
                    }
                    else {
                        p_data->SubcatchVars = subVars;
                        p_data->NodeVars     = nodeVars;
                        p_data->LinkVars     = linkVars;
                        p_data->SysVars      = sysVars;
                    }
                }

                // --- read data just before start of output results
                if (errorcode < 400) {
                    offset64 = (int64_t)p_data->ResultsPos - 3 * (int64_t)RECORDSIZE;
                    if (offset64 < 0 ||
                        _fseek(p_data->file, (F_OFF)offset64, SEEK_SET) != 0 ||
                        fread(&startDate, DATESIZE, 1, p_data->file) != 1 ||
                        fread(&reportStep, RECORDSIZE, 1, p_data->file) != 1) {
                        errorcode = 435;
                    }
                    else if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
                             !safe_mul_i64(p_data->Nnodes, p_data->NodeVars, &nodeWords) ||
                             !safe_mul_i64(p_data->Nlinks, p_data->LinkVars, &linkWords) ||
                             !safe_add_i64(subWords, nodeWords, &totalWords) ||
                             !safe_add_i64(totalWords, linkWords, &totalWords) ||
                             !safe_add_i64(totalWords, p_data->SysVars, &totalWords) ||
                             !safe_mul_i64(totalWords, RECORDSIZE, &bpp) ||
                             !safe_add_i64(bpp, DATESIZE, &bpp) ||
                             !offset_fits_foff(bpp)) {
                        errorcode = 435;
                    }
                    else {
                        p_data->StartDate      = startDate;
                        p_data->ReportStep     = reportStep;
                        p_data->BytesPerPeriod = (F_OFF)bpp;
                    }
                }
            }
// ############################################################################
        }
    }

    // If error close the binary file, keeping the caller's handle valid
    // for subsequent SMO_checkError / SMO_close calls.
    if (errorcode > 400) {
        set_error(p_data->error_handle, errorcode);
        resetHandleData(p_data);
    }

    return errorcode;
}

int EXPORT_OUT_API SMO_getVersion(SMO_Handle p_handle, int *version)
//
//  Input:   p_handle = pointer to SMO_Handle struct
//  Output:  version SWMM version
//  Returns: error code
//
//  Purpose: Returns SWMM version that wrote binary file
//
{
    int     errorcode = 0;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || version == NULL)
        return -1;
    else if (p_data->file == NULL)
        errorcode = 434;
    else {
        if (_fseek(p_data->file, 1 * (F_OFF)RECORDSIZE, SEEK_SET) != 0 ||
            fread(version, RECORDSIZE, 1, p_data->file) != 1)
            errorcode = 436;
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getProjectSize(SMO_Handle p_handle, int **elementCount, int *length)
//
//   Purpose: Returns project size.
//
{
    int     errorcode = 0;
    int     *temp;
    data_t  *p_data;

    p_data = (data_t*)p_handle;

    if (p_data == NULL || elementCount == NULL || length == NULL)
        return -1;

    *elementCount = NULL;
    *length = NELEMENTTYPES;

    if (MEMCHECK(temp = newIntArray(*length)))
        errorcode = 414;
    else {
        temp[0] = p_data->Nsubcatch;
        temp[1] = p_data->Nnodes;
        temp[2] = p_data->Nlinks;
        temp[3] = 1;   // NSystems
        temp[4] = p_data->Npolluts;

        *elementCount = temp;
    }

    return set_error(p_data->error_handle, errorcode);
}


int EXPORT_OUT_API SMO_getUnits(SMO_Handle p_handle, int **unitFlag, int *length)
//
//  Purpose: Returns unit flags for unit_system, flow, and pollutants.
//
{
    int     errorcode = 0;
    int     outLen = 0;
    int*    temp = NULL;
    int64_t pollBytes = 0, offset64 = 0;
    data_t* p_data;

    p_data = (data_t*)p_handle;

    if (p_data == NULL || unitFlag == NULL || length == NULL)
        return -1;

    *unitFlag = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (p_data->Npolluts < 0 || p_data->Npolluts > INT_MAX - 2)
        errorcode = 435;
    else {
        outLen = (p_data->Npolluts > 0) ? (2 + p_data->Npolluts) : 3;
        if (MEMCHECK(temp = newIntArray(outLen)))
            errorcode = 414;
        else {
            // Set flow units flag
            if (_fseek(p_data->file, 2 * (F_OFF)RECORDSIZE, SEEK_SET) != 0 ||
                fread(&temp[1], RECORDSIZE, 1, p_data->file) != 1) {
                errorcode = 435;
            }
            else {
                // Set unit system based on flow flag
                if (temp[1] < SMO_CMS)
                    temp[0] = SMO_US;
                else
                    temp[0] = SMO_SI;

                // Set conc units flag
                if (p_data->Npolluts == 0)
                    temp[2] = SMO_NONE;
                else if (!safe_mul_i64(p_data->Npolluts, RECORDSIZE, &pollBytes) ||
                         pollBytes > (int64_t)p_data->ObjPropPos) {
                    errorcode = 435;
                }
                else {
                    offset64 = (int64_t)p_data->ObjPropPos - pollBytes;
                    if (_fseek(p_data->file, (F_OFF)offset64, SEEK_SET) != 0 ||
                        fread(&temp[2], RECORDSIZE, (size_t)p_data->Npolluts,
                              p_data->file) != (size_t)p_data->Npolluts) {
                        errorcode = 435;
                    }
                }
            }

            if (errorcode != 0)
                free(temp);
            else {
                *unitFlag = temp;
                *length = outLen;
            }
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getStartDate(SMO_Handle p_handle, double *date)
//
//	Purpose: 
//    Returns report start date
//
//  Note: 
//    If reporting start date > simulation start date (a report start 
//    delay) then the saved starting report date is one reporting 
//    period prior to the date of the first reported result
//
{
    int     errorcode = 0;
    data_t *p_data;

    if (date == NULL)
        return -1;

    *date = -1.0;

    p_data = (data_t *)p_handle;

    if (p_data == NULL)
        return -1;
    else
        *date = p_data->StartDate;

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getTimes(SMO_Handle p_handle, SMO_time code, int *time)
//
//   Purpose: Returns step size and number of periods.
//
{
    int    errorcode = 0;
    data_t *p_data;

    if (time == NULL)
        return -1;

    *time = -1;

    p_data = (data_t *)p_handle;

    if (p_data == NULL)
        return -1;
    else {
        switch (code) {
            case SMO_reportStep:
                *time = p_data->ReportStep;
                break;
            case SMO_numPeriods:
                *time = (int)p_data->Nperiods;
                break;
            default:
                errorcode = 421;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getElementName(SMO_Handle p_handle, SMO_elementType type,
    int index, char **name, int *length)
//
//  Purpose: Given an element index returns the element name.
//
{
    int    idx = -1, errorcode = 0;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL)
        return 410;
    if (name == NULL || length == NULL)
        return -1;

    *name = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 411;
    else {
        switch (type) {
            case SMO_subcatch:
                if (index < 0 || index >= p_data->Nsubcatch)
                    errorcode = 423;
                else
                    idx = index;
                break;

            case SMO_node:
                if (index < 0 || index >= p_data->Nnodes)
                    errorcode = 423;
                else
                    idx = p_data->Nsubcatch + index;
                break;

            case SMO_link:
                if (index < 0 || index >= p_data->Nlinks)
                    errorcode = 423;
                else
                    idx = p_data->Nsubcatch + p_data->Nnodes + index;
                break;

            case SMO_pollut:
                if (index < 0 || index >= p_data->Npolluts)
                    errorcode = 423;
                else
                    idx = p_data->Nsubcatch + p_data->Nnodes + p_data->Nlinks +
                          index;
                break;

            default:
                errorcode = 421;
        }

        // Initialize the name array if necessary
        if (!errorcode && p_data->elementNames == NULL)
            errorcode = initElementNames(p_data);

        if (!errorcode) {
            if (p_data->elementNames == NULL ||
                p_data->elementNames[idx].IDname == NULL ||
                p_data->elementNames[idx].length < 0) {
                errorcode = 435;
            }
            else {
                int nameLen = p_data->elementNames[idx].length;
                char *buf = newCharArray(nameLen + 1);
                if (buf == NULL)
                    errorcode = 411;
                else {
                    if (nameLen > 0)
                        memcpy(buf, p_data->elementNames[idx].IDname, (size_t)nameLen);
                    buf[nameLen] = '\0';
                    *name = buf;
                    *length = nameLen;
                }
            }
        }
    }

    return set_error(p_data->error_handle, errorcode);
}



int EXPORT_OUT_API SMO_getDateTime(SMO_Handle p_handle, int periodIndex, double *date)
//
//  Purpose: Return the REAL8 timestamp at a given 0-based period index.
//
{
    int    errorcode = 0;
    double val = -1.0;
    data_t *p_data = (data_t *)p_handle;

    if (!date) return -1;
    *date = -1.0;

    if (p_data == NULL) return -1;
    else if (p_data->file == NULL) errorcode = 434;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods) errorcode = 422;
    else {
        errorcode = getTimeValue(p_data, periodIndex, &val);
        if (!errorcode) *date = val;
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getDateSeries(SMO_Handle p_handle, int startPeriod, int endPeriod,
                                     double **outDateArray, int *length)
//
//  Purpose: Return an array of REAL8 timestamps for [startPeriod, endPeriod] (0-based, inclusive).
//
{
    int     k, len, errorcode = 0;
    double *temp = NULL;
    data_t *p_data = (data_t *)p_handle;

    if (!outDateArray || !length) return -1;
    *outDateArray = NULL;
    *length = 0;

    if (p_data == NULL) return -1;
    else if (p_data->file == NULL) errorcode = 434;
    else if (startPeriod < 0 || endPeriod < startPeriod || endPeriod >= p_data->Nperiods)
        errorcode = 422;
    else {
        len = endPeriod - startPeriod + 1;
        if ((size_t)len > SIZE_MAX / sizeof(double))
            errorcode = 411;
        else
            temp = (double *)malloc((size_t)len * sizeof(double));
        if (!errorcode && !temp) errorcode = 411;
        if (!errorcode) {
            for (k = 0; k < len; k++) {
                errorcode = getTimeValue(p_data, startPeriod + k, &temp[k]);
                if (errorcode) break;
            }
            if (!errorcode) {
                *outDateArray = temp;
                *length = len;
            }
        }
    }
    if (errorcode && temp) { free(temp); *outDateArray = NULL; *length = 0; }
    return set_error(p_data->error_handle, errorcode);
}

void  EXPORT_OUT_API SMO_decodeDate(double date, int *year, int *month, int *day,
      int *hour, int *minute, int *second, int *dayOfWeek)
//
//  Input:  date = an encoded date in decimal days
//  Output: date's year, month of year, day of month, time of day (hour,
//           minute, second), and day of week
//  Purpose: retrieves the calendar date and clock time of an encoded date.
//  Note:   output pointers must be non NULL
{
    if (!year || !month || !day || !hour || !minute || !second || !dayOfWeek)
        return;
    datetime_decodeDate(date, year, month, day);
    datetime_decodeTime(date, hour, minute, second);
    *dayOfWeek = datetime_dayOfWeek(date);
}



int EXPORT_OUT_API SMO_getSubcatchSeries(SMO_Handle p_handle, int subcatchIndex,
    SMO_subcatchAttribute attr, int startPeriod, int endPeriod,
    float **outValueArray, int *length)
//
//  Purpose: Get time series results for particular attribute. Specify series
//  start and length using timeIndex and length respectively.
//
{
    int    k, len, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (subcatchIndex < 0 || subcatchIndex >= p_data->Nsubcatch)
        errorcode = 420;
    else if ((int)attr < 0 || (int)attr >= p_data->SubcatchVars)
        errorcode = 421;
    else if (startPeriod < 0 || endPeriod < startPeriod ||
        endPeriod >= p_data->Nperiods)
        errorcode = 422;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(len = endPeriod - startPeriod + 1))
        errorcode = 411;
    else {
        // loop over and build time series
        for (k = 0; k < len; k++) {
            errorcode = getSubcatchValue(p_data, startPeriod + k, subcatchIndex, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = len;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getNodeSeries(SMO_Handle p_handle, int nodeIndex,
    SMO_nodeAttribute attr, int startPeriod, int endPeriod,
    float **outValueArray, int *length)
//
//  Purpose: Get time series results for particular attribute. Specify series
//  start and length using timeIndex and length respectively.
//
{
    int    k, len, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (nodeIndex < 0 || nodeIndex >= p_data->Nnodes)
        errorcode = 420;
    else if ((int)attr < 0 || (int)attr >= p_data->NodeVars)
        errorcode = 421;
    else if (startPeriod < 0 || endPeriod < startPeriod ||
        endPeriod >= p_data->Nperiods)
        errorcode = 422;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(len = endPeriod - startPeriod + 1))
        errorcode = 411;
    else {
        // loop over and build time series
        for (k = 0; k < len; k++) {
            errorcode = getNodeValue(p_data, startPeriod + k, nodeIndex, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = len;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getLinkSeries(SMO_Handle p_handle, int linkIndex,
    SMO_linkAttribute attr, int startPeriod, int endPeriod,
    float **outValueArray, int *length)
//
//  Purpose: Get time series results for particular attribute. Specify series
//  start and length using timeIndex and length respectively.
//
{
    int    k, len, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (linkIndex < 0 || linkIndex >= p_data->Nlinks)
        errorcode = 420;
    else if ((int)attr < 0 || (int)attr >= p_data->LinkVars)
        errorcode = 421;
    else if (startPeriod < 0 || endPeriod < startPeriod ||
        endPeriod >= p_data->Nperiods)
        errorcode = 422;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(len = endPeriod - startPeriod + 1))
        errorcode = 411;
    else {
        // loop over and build time series
        for (k = 0; k < len; k++) {
            errorcode = getLinkValue(p_data, startPeriod + k, linkIndex, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = len;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getSystemSeries(SMO_Handle p_handle, SMO_systemAttribute attr,
    int startPeriod, int endPeriod, float **outValueArray, int *length)
//
//  Purpose: Get time series results for particular attribute. Specify series
//  start and length using timeIndex and length respectively.
//
{
    int    k, len, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if ((int)attr < 0 || (int)attr >= p_data->SysVars)
        errorcode = 421;
    else if (startPeriod < 0 || endPeriod < startPeriod ||
        endPeriod >= p_data->Nperiods)
        errorcode = 422;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(len = endPeriod - startPeriod + 1))
        errorcode = 411;
    else {
        // loop over and build time series
        for (k = 0; k < len; k++) {
            errorcode = getSystemValue(p_data, startPeriod + k, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = len;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getSubcatchAttribute(SMO_Handle p_handle, int periodIndex,
    SMO_subcatchAttribute attr, float **outValueArray, int *length)
//
//   Purpose: For all subcatchments at given time, get a particular attribute.
//
{
    int    k, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if ((int)attr < 0 || (int)attr >= p_data->SubcatchVars)
        errorcode = 421;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (p_data->Nsubcatch == 0)
        errorcode = 0;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(p_data->Nsubcatch))
        errorcode = 411;
    else {
        // loop over and pull result
        for (k = 0; k < p_data->Nsubcatch; k++) {
            errorcode = getSubcatchValue(p_data, periodIndex, k, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = p_data->Nsubcatch;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getNodeAttribute(SMO_Handle p_handle, int periodIndex,
    SMO_nodeAttribute attr, float **outValueArray, int *length)
//
//  Purpose: For all nodes at given time, get a particular attribute.
//
{
    int    k, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if ((int)attr < 0 || (int)attr >= p_data->NodeVars)
        errorcode = 421;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (p_data->Nnodes == 0)
        errorcode = 0;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(p_data->Nnodes))
        errorcode = 411;
    else {
        // loop over and pull result
        for (k = 0; k < p_data->Nnodes; k++) {
            errorcode = getNodeValue(p_data, periodIndex, k, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = p_data->Nnodes;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getLinkAttribute(SMO_Handle p_handle, int periodIndex,
    SMO_linkAttribute attr, float **outValueArray, int *length)
//
//  Purpose: For all links at given time, get a particular attribute.
//
{
    int    k, errorcode = 0;
    float  *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if ((int)attr < 0 || (int)attr >= p_data->LinkVars)
        errorcode = 421;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (p_data->Nlinks == 0)
        errorcode = 0;
    // Check memory for outValues
    else if MEMCHECK(temp = newFloatArray(p_data->Nlinks))
        errorcode = 411;
    else {
        // loop over and pull result
        for (k = 0; k < p_data->Nlinks; k++) {
            errorcode = getLinkValue(p_data, periodIndex, k, attr, &temp[k]);
            if (errorcode) break;
        }

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = p_data->Nlinks;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getSystemAttribute(SMO_Handle p_handle, int periodIndex,
    SMO_systemAttribute attr, float **outValueArray, int *length)
//
//  Purpose: For the system at given time, get a particular attribute.
//
{
    int     errorcode = 0;
    float   *temp = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || length == NULL)
        return -1;

    *outValueArray = NULL;
    *length = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if ((int)attr < 0 || (int)attr >= p_data->SysVars)
        errorcode = 421;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if MEMCHECK(temp = newFloatArray(1))
        errorcode = 411;
    else {
        // don't need to loop since there's only one system
        errorcode = getSystemValue(p_data, periodIndex, attr, &temp[0]);

        if (errorcode)
            free(temp);
        else {
            *outValueArray = temp;
            *length        = 1;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getSubcatchResult(SMO_Handle p_handle, int periodIndex,
    int subcatchIndex, float **outValueArray, int *arrayLength)
//
// Purpose: For a subcatchment at given time, get all attributes.
//
{
    int     errorcode = 0;
    float   *temp = NULL;
    F_OFF   offset = 0;
    int64_t elemOff = 0;
    data_t  *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || arrayLength == NULL)
        return -1;

    *outValueArray = NULL;
    *arrayLength = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (subcatchIndex < 0 || subcatchIndex >= p_data->Nsubcatch)
        errorcode = 423;
    else if (p_data->SubcatchVars == 0)
        errorcode = 0;
    else if MEMCHECK(temp = newFloatArray(p_data->SubcatchVars))
        errorcode = 411;
    else {
        if (!safe_mul_i64(subcatchIndex, p_data->SubcatchVars, &elemOff) ||
            (errorcode = calcResultOffset(p_data, periodIndex, elemOff, &offset)) != 0 ||
            _fseek(p_data->file, offset, SEEK_SET) != 0 ||
            fread(temp, RECORDSIZE, (size_t)p_data->SubcatchVars, p_data->file) !=
                (size_t)p_data->SubcatchVars) {
            if (!errorcode) errorcode = 435;
            free(temp);
        }
        else {
            *outValueArray = temp;
            *arrayLength   = p_data->SubcatchVars;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getNodeResult(SMO_Handle p_handle, int periodIndex,
    int nodeIndex, float **outValueArray, int *arrayLength)
//
//	Purpose: For a node at given time, get all attributes.
//
{
    int     errorcode = 0;
    float   *temp = NULL;
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeOff = 0, elemOff = 0;
    data_t  *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || arrayLength == NULL)
        return -1;

    *outValueArray = NULL;
    *arrayLength = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (nodeIndex < 0 || nodeIndex >= p_data->Nnodes)
        errorcode = 423;
    else if (p_data->NodeVars == 0)
        errorcode = 0;
    else if MEMCHECK(temp = newFloatArray(p_data->NodeVars))
        errorcode = 411;
    else {
        if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
            !safe_mul_i64(nodeIndex, p_data->NodeVars, &nodeOff) ||
            !safe_add_i64(subWords, nodeOff, &elemOff) ||
            (errorcode = calcResultOffset(p_data, periodIndex, elemOff, &offset)) != 0 ||
            _fseek(p_data->file, offset, SEEK_SET) != 0 ||
            fread(temp, RECORDSIZE, (size_t)p_data->NodeVars, p_data->file) !=
                (size_t)p_data->NodeVars) {
            if (!errorcode) errorcode = 435;
            free(temp);
        }
        else {
            *outValueArray = temp;
            *arrayLength   = p_data->NodeVars;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getLinkResult(SMO_Handle p_handle, int periodIndex,
    int linkIndex, float **outValueArray, int *arrayLength)
//
//	Purpose: For a link at given time, get all attributes.
//
{
    int     errorcode = 0;
    float   *temp = NULL;
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeWords = 0, linkOff = 0, elemOff = 0;
    data_t  *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || arrayLength == NULL)
        return -1;

    *outValueArray = NULL;
    *arrayLength = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (linkIndex < 0 || linkIndex >= p_data->Nlinks)
        errorcode = 423;
    else if (p_data->LinkVars == 0)
        errorcode = 0;
    else if MEMCHECK(temp = newFloatArray(p_data->LinkVars))
        errorcode = 411;
    else {
        if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
            !safe_mul_i64(p_data->Nnodes, p_data->NodeVars, &nodeWords) ||
            !safe_mul_i64(linkIndex, p_data->LinkVars, &linkOff) ||
            !safe_add_i64(subWords, nodeWords, &elemOff) ||
            !safe_add_i64(elemOff, linkOff, &elemOff) ||
            (errorcode = calcResultOffset(p_data, periodIndex, elemOff, &offset)) != 0 ||
            _fseek(p_data->file, offset, SEEK_SET) != 0 ||
            fread(temp, RECORDSIZE, (size_t)p_data->LinkVars, p_data->file) !=
                (size_t)p_data->LinkVars) {
            if (!errorcode) errorcode = 435;
            free(temp);
        }
        else {
            *outValueArray = temp;
            *arrayLength   = p_data->LinkVars;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

int EXPORT_OUT_API SMO_getSystemResult(SMO_Handle p_handle, int periodIndex,
    int dummyIndex, float **outValueArray, int *arrayLength)
//
//	Purpose: For the system at given time, get all attributes.
//
{
    int     errorcode = 0;
    float   *temp = NULL;
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeWords = 0, linkWords = 0, elemOff = 0;
    data_t  *p_data;

    (void)dummyIndex;
    p_data = (data_t *)p_handle;

    if (p_data == NULL || outValueArray == NULL || arrayLength == NULL)
        return -1;

    *outValueArray = NULL;
    *arrayLength = 0;

    if (p_data->file == NULL)
        errorcode = 434;
    else if (periodIndex < 0 || periodIndex >= p_data->Nperiods)
        errorcode = 422;
    else if (p_data->SysVars == 0)
        errorcode = 0;
    else if MEMCHECK(temp = newFloatArray(p_data->SysVars))
        errorcode = 411;
    else {
        if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
            !safe_mul_i64(p_data->Nnodes, p_data->NodeVars, &nodeWords) ||
            !safe_mul_i64(p_data->Nlinks, p_data->LinkVars, &linkWords) ||
            !safe_add_i64(subWords, nodeWords, &elemOff) ||
            !safe_add_i64(elemOff, linkWords, &elemOff) ||
            (errorcode = calcResultOffset(p_data, periodIndex, elemOff, &offset)) != 0 ||
            _fseek(p_data->file, offset, SEEK_SET) != 0 ||
            fread(temp, RECORDSIZE, (size_t)p_data->SysVars, p_data->file) !=
                (size_t)p_data->SysVars) {
            if (!errorcode) errorcode = 435;
            free(temp);
        }
        else {
            *outValueArray = temp;
            *arrayLength   = p_data->SysVars;
        }
    }

    return set_error(p_data->error_handle, errorcode);
}

void EXPORT_OUT_API SMO_freeMemory(void *array)
//
//  Purpose: Frees memory allocated by API calls
//
{
    free(array);
}

void EXPORT_OUT_API SMO_clearError(SMO_Handle p_handle) {
    data_t *p_data;

    p_data = (data_t *)p_handle;
    if (p_data != NULL)
        clear_error(p_data->error_handle);
}

int EXPORT_OUT_API SMO_checkError(SMO_Handle p_handle, char **msg_buffer) {
    int    errorcode = 0;
    char   *temp      = NULL;
    data_t *p_data;

    p_data = (data_t *)p_handle;

    if (p_data == NULL || p_data->error_handle == NULL || msg_buffer == NULL)
        return -1;
    else {
        errorcode = p_data->error_handle->error_status;
        if (errorcode)
            temp = check_error(p_data->error_handle);

        *msg_buffer = temp;
    }

    return errorcode;
}

void errorLookup(int errcode, char *dest_msg, int dest_len)
//
//  Purpose: takes error code returns error message
//
{
    const char *msg;
    size_t max_copy;

    if (dest_msg == NULL || dest_len <= 0)
        return;

    switch (errcode) {
        case 10:
            msg = WARN10;
            break;
        case 410:
            msg = "Input Error 410: null handle pointer";
            break;
        case 411:
        case 414:
            msg = ERR411;
            break;
        case 420:
        case 423:
            msg = ERR423;
            break;
        case 421:
            msg = ERR421;
            break;
        case 422:
            msg = ERR422;
            break;
        case 424:
            msg = ERR424;
            break;
        case 434:
            msg = ERR434;
            break;
        case 435:
            msg = ERR435;
            break;
        case 436:
            msg = ERR436;
            break;
        default:
            msg = ERR440;
    }

    max_copy = (size_t)dest_len - 1;
    if (max_copy >= MAXMSG)
        max_copy = MAXMSG - 1;
    strncpy(dest_msg, msg, max_copy);
    dest_msg[max_copy] = '\0';
}

// Local functions:
static int safe_add_i64(int64_t a, int64_t b, int64_t *out) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
        return 0;
    *out = a + b;
    return 1;
}

static int safe_mul_i64(int64_t a, int64_t b, int64_t *out) {
    if (a == 0 || b == 0) {
        *out = 0;
        return 1;
    }
    if (a > 0) {
        if (b > 0 && a > INT64_MAX / b) return 0;
        if (b < 0 && b < INT64_MIN / a) return 0;
    }
    else {
        if (b > 0 && a < INT64_MIN / b) return 0;
        if (b < 0 && a < INT64_MAX / b) return 0;
    }
    *out = a * b;
    return 1;
}

static int offset_fits_foff(int64_t v) {
    if (v < 0)
        return 0;
    if (sizeof(F_OFF) < sizeof(int64_t) && v > INT_MAX)
        return 0;
    return 1;
}

static int calcResultOffset(const data_t *p_data, int timeIndex,
                            int64_t elementWordOffset, F_OFF *outOffset) {
    int64_t periodBytes = 0, base = 0, elemBytes = 0, off64 = 0;

    if (timeIndex < 0 || elementWordOffset < 0)
        return 435;
    if (!safe_mul_i64((int64_t)timeIndex, (int64_t)p_data->BytesPerPeriod, &periodBytes) ||
        !safe_add_i64((int64_t)p_data->ResultsPos, periodBytes, &base) ||
        !safe_add_i64(base, 2 * (int64_t)RECORDSIZE, &base) ||
        !safe_mul_i64(elementWordOffset, RECORDSIZE, &elemBytes) ||
        !safe_add_i64(base, elemBytes, &off64) ||
        !offset_fits_foff(off64)) {
        return 435;
    }
    *outOffset = (F_OFF)off64;
    return 0;
}

static void freeElementNames(data_t *p_data) {
    int64_t n = 0;
    int i;

    if (p_data->elementNames != NULL) {
        if (p_data->Nsubcatch >= 0 && p_data->Nnodes >= 0 &&
            p_data->Nlinks >= 0 && p_data->Npolluts >= 0 &&
            safe_add_i64(p_data->Nsubcatch, p_data->Nnodes, &n) &&
            safe_add_i64(n, p_data->Nlinks, &n) &&
            safe_add_i64(n, p_data->Npolluts, &n) &&
            n <= INT_MAX) {
            for (i = 0; i < (int)n; i++)
                free(p_data->elementNames[i].IDname);
        }
        free(p_data->elementNames);
        p_data->elementNames = NULL;
    }
}

static void resetHandleData(data_t *p_data) {
    freeElementNames(p_data);
    if (p_data->file != NULL) {
        fclose(p_data->file);
        p_data->file = NULL;
    }
    p_data->name[0] = '\0';
    p_data->Nperiods = 0;
    p_data->FlowUnits = 0;
    p_data->Nsubcatch = 0;
    p_data->Nnodes = 0;
    p_data->Nlinks = 0;
    p_data->Npolluts = 0;
    p_data->SubcatchVars = 0;
    p_data->NodeVars = 0;
    p_data->LinkVars = 0;
    p_data->SysVars = 0;
    p_data->StartDate = 0.0;
    p_data->ReportStep = 0;
    p_data->IDPos = 0;
    p_data->ObjPropPos = 0;
    p_data->ResultsPos = 0;
    p_data->BytesPerPeriod = 0;
}

int validateFile(data_t *p_data, F_OFF *fileSize) {
    INT4     magic1 = 0, magic2 = 0, errcode = 0, nperiods = 0;
    uint32_t idPos = 0, objPropPos = 0, resultsPos = 0;
    F_OFF    fsize = 0;
    int      errorcode = 0;

    if (_fseek(p_data->file, 0, SEEK_END) != 0)
        return 435;
    fsize = _ftell(p_data->file);
    if (fsize < (F_OFF)(7 * RECORDSIZE))
        return 435;
    if (fileSize != NULL)
        *fileSize = fsize;

    // --- fast forward to end and read epilogue
    if (_fseek(p_data->file, -6 * (F_OFF)RECORDSIZE, SEEK_END) != 0)
        return 435;
    if (fread(&idPos, RECORDSIZE, 1, p_data->file) != 1 ||
        fread(&objPropPos, RECORDSIZE, 1, p_data->file) != 1 ||
        fread(&resultsPos, RECORDSIZE, 1, p_data->file) != 1 ||
        fread(&nperiods, RECORDSIZE, 1, p_data->file) != 1 ||
        fread(&errcode, RECORDSIZE, 1, p_data->file) != 1 ||
        fread(&magic2, RECORDSIZE, 1, p_data->file) != 1)
        return 435;

    // --- rewind and read magic number from beginning of the file
    if (_fseek(p_data->file, 0, SEEK_SET) != 0)
        return 435;
    if (fread(&magic1, RECORDSIZE, 1, p_data->file) != 1)
        return 435;

    p_data->IDPos      = (F_OFF)idPos;
    p_data->ObjPropPos = (F_OFF)objPropPos;
    p_data->ResultsPos = (F_OFF)resultsPos;
    p_data->Nperiods   = (long)nperiods;

    // Is this a valid SWMM binary output file?
    if (magic1 != magic2)
        errorcode = 435;
    // Validate epilogue file offsets are ordered and within file bounds
    else if ((uint64_t)idPos > (uint64_t)fsize ||
             (uint64_t)objPropPos > (uint64_t)fsize ||
             (uint64_t)resultsPos > (uint64_t)fsize ||
             objPropPos < idPos ||
             resultsPos < objPropPos ||
             resultsPos < (uint32_t)(3 * RECORDSIZE))
        errorcode = 435;
    // Does the binary file contain results?
    else if (nperiods <= 0)
        errorcode = 436;
    // Were there problems with the model run?
    else if (errcode != 0)
        errorcode = 10;

    return errorcode;
}

int initElementNames(data_t *p_data) {
    int     j;
    int64_t numNames64 = 0;
    F_OFF   fileSize = 0, curPos = 0;

    if (p_data->Nsubcatch < 0 || p_data->Nnodes < 0 ||
        p_data->Nlinks < 0 || p_data->Npolluts < 0 ||
        !safe_add_i64(p_data->Nsubcatch, p_data->Nnodes, &numNames64) ||
        !safe_add_i64(numNames64, p_data->Nlinks, &numNames64) ||
        !safe_add_i64(numNames64, p_data->Npolluts, &numNames64) ||
        numNames64 > INT_MAX) {
        return 435;
    }

    if (numNames64 == 0)
        return 0;

    if (_fseek(p_data->file, 0, SEEK_END) != 0)
        return 435;
    fileSize = _ftell(p_data->file);
    if (fileSize < 0)
        return 435;

    // Position the file to the start of the ID entries
    if (_fseek(p_data->file, p_data->IDPos, SEEK_SET) != 0)
        return 435;

    // allocate memory for array of idEntries
    p_data->elementNames = (idEntry*)calloc((size_t)numNames64, sizeof(idEntry));
    if (p_data->elementNames == NULL)
        return 411;

    for (j = 0; j < (int)numNames64; j++) {
        INT4 nameLen = 0;
        if (fread(&nameLen, RECORDSIZE, 1, p_data->file) != 1) {
            freeElementNames(p_data);
            return 435;
        }
        curPos = _ftell(p_data->file);
        if (nameLen < 0 || nameLen >= INT_MAX || curPos < 0 ||
            (F_OFF)nameLen > fileSize - curPos) {
            freeElementNames(p_data);
            return 435;
        }

        p_data->elementNames[j].IDname =
            (char*)calloc((size_t)nameLen + 1, sizeof(char));
        if (p_data->elementNames[j].IDname == NULL) {
            freeElementNames(p_data);
            return 411;
        }
        p_data->elementNames[j].length = nameLen;

        if (nameLen > 0 &&
            fread(p_data->elementNames[j].IDname, sizeof(char),
                  (size_t)nameLen, p_data->file) != (size_t)nameLen) {
            freeElementNames(p_data);
            return 435;
        }
    }

    return 0;
}

int getTimeValue(data_t *p_data, int timeIndex, double *outValue) {
    int64_t periodBytes = 0, off64 = 0;
    double  value = 0.0;

    if (timeIndex < 0 ||
        !safe_mul_i64((int64_t)timeIndex, (int64_t)p_data->BytesPerPeriod, &periodBytes) ||
        !safe_add_i64((int64_t)p_data->ResultsPos, periodBytes, &off64) ||
        !offset_fits_foff(off64)) {
        return 435;
    }

    // --- re-position the file and read the result
    if (_fseek(p_data->file, (F_OFF)off64, SEEK_SET) != 0 ||
        fread(&value, DATESIZE, 1, p_data->file) != 1) {
        return 435;
    }

    *outValue = value;
    return 0;
}

int getSubcatchValue(data_t *p_data, int timeIndex, int subcatchIndex,
    SMO_subcatchAttribute attr, float *outValue) {
    F_OFF   offset = 0;
    int64_t elemOff = 0;
    float   value = 0.0f;
    int     err;

    if (!safe_mul_i64(subcatchIndex, p_data->SubcatchVars, &elemOff) ||
        !safe_add_i64(elemOff, (int64_t)attr, &elemOff)) {
        return 435;
    }
    err = calcResultOffset(p_data, timeIndex, elemOff, &offset);
    if (err != 0)
        return err;

    // --- re-position the file and read the result
    if (_fseek(p_data->file, offset, SEEK_SET) != 0 ||
        fread(&value, RECORDSIZE, 1, p_data->file) != 1) {
        return 435;
    }

    *outValue = value;
    return 0;
}

int getNodeValue(data_t *p_data, int timeIndex, int nodeIndex,
    SMO_nodeAttribute attr, float *outValue) {
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeOff = 0, elemOff = 0;
    float   value = 0.0f;
    int     err;

    if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
        !safe_mul_i64(nodeIndex, p_data->NodeVars, &nodeOff) ||
        !safe_add_i64(subWords, nodeOff, &elemOff) ||
        !safe_add_i64(elemOff, (int64_t)attr, &elemOff)) {
        return 435;
    }
    err = calcResultOffset(p_data, timeIndex, elemOff, &offset);
    if (err != 0)
        return err;

    // --- re-position the file and read the result
    if (_fseek(p_data->file, offset, SEEK_SET) != 0 ||
        fread(&value, RECORDSIZE, 1, p_data->file) != 1) {
        return 435;
    }

    *outValue = value;
    return 0;
}

int getLinkValue(data_t *p_data, int timeIndex, int linkIndex,
    SMO_linkAttribute attr, float *outValue) {
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeWords = 0, linkOff = 0, elemOff = 0;
    float   value = 0.0f;
    int     err;

    if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
        !safe_mul_i64(p_data->Nnodes, p_data->NodeVars, &nodeWords) ||
        !safe_mul_i64(linkIndex, p_data->LinkVars, &linkOff) ||
        !safe_add_i64(subWords, nodeWords, &elemOff) ||
        !safe_add_i64(elemOff, linkOff, &elemOff) ||
        !safe_add_i64(elemOff, (int64_t)attr, &elemOff)) {
        return 435;
    }
    err = calcResultOffset(p_data, timeIndex, elemOff, &offset);
    if (err != 0)
        return err;

    // --- re-position the file and read the result
    if (_fseek(p_data->file, offset, SEEK_SET) != 0 ||
        fread(&value, RECORDSIZE, 1, p_data->file) != 1) {
        return 435;
    }

    *outValue = value;
    return 0;
}

int getSystemValue(data_t *p_data, int timeIndex, SMO_systemAttribute attr,
    float *outValue) {
    F_OFF   offset = 0;
    int64_t subWords = 0, nodeWords = 0, linkWords = 0, elemOff = 0;
    float   value = 0.0f;
    int     err;

    if (!safe_mul_i64(p_data->Nsubcatch, p_data->SubcatchVars, &subWords) ||
        !safe_mul_i64(p_data->Nnodes, p_data->NodeVars, &nodeWords) ||
        !safe_mul_i64(p_data->Nlinks, p_data->LinkVars, &linkWords) ||
        !safe_add_i64(subWords, nodeWords, &elemOff) ||
        !safe_add_i64(elemOff, linkWords, &elemOff) ||
        !safe_add_i64(elemOff, (int64_t)attr, &elemOff)) {
        return 435;
    }
    err = calcResultOffset(p_data, timeIndex, elemOff, &offset);
    if (err != 0)
        return err;

    // --- re-position the file and read the result
    if (_fseek(p_data->file, offset, SEEK_SET) != 0 ||
        fread(&value, RECORDSIZE, 1, p_data->file) != 1) {
        return 435;
    }

    *outValue = value;
    return 0;
}

int _fopen(FILE **f, const char *name, const char *mode) {
    //
    //  Purpose: Substitute for fopen_s on platforms where it doesn't exist
    //  Note: fopen_s is part of C++11 standard
    //
    int ret = 0;
#ifdef _MSC_VER
    ret = (int)fopen_s(f, name, mode);
#else
    *f = fopen(name, mode);
    if (!*f)
        ret = -1;
#endif
    return ret;
}

int _fseek(FILE *stream, F_OFF offset, int whence)
//
//  Purpose: Selects platform fseek() for large file support
//
{
#ifdef _MSC_VER
#define FSEEK64 _fseeki64
#else
#define FSEEK64 fseeko
#endif

    return FSEEK64(stream, offset, whence);
}

F_OFF _ftell(FILE *stream)
//
//  Purpose: Selects platform ftell() for large file support
//
{
#ifdef _MSC_VER
#define FTELL64 _ftelli64
#else
#define FTELL64 ftello
#endif
    return FTELL64(stream);
}

float *newFloatArray(int n)
//
//  Warning: Caller must free memory allocated by this function.
//
{
    if (n < 0 || (size_t)n > SIZE_MAX / sizeof(float))
        return NULL;
    return (float *)malloc((size_t)n * sizeof(float));
}

int *newIntArray(int n)
//
//  Warning: Caller must free memory allocated by this function.
//
{
    if (n < 0 || (size_t)n > SIZE_MAX / sizeof(int))
        return NULL;
    return (int *)malloc((size_t)n * sizeof(int));
}

char *newCharArray(int n)
//
//  Warning: Caller must free memory allocated by this function.
//
{
    if (n < 0 || (size_t)n > SIZE_MAX / sizeof(char))
        return NULL;
    return (char *)malloc((size_t)n * sizeof(char));
}
