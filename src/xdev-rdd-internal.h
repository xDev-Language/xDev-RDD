/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-internal.h
 *
 */

#ifndef XDEV_RDD_INTERNAL_H
#define XDEV_RDD_INTERNAL_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "xdev-rdd.h"

/* ---------------------------------------------------------------------------------------------
   Constants
   --------------------------------------------------------------------------------------------- */

typedef enum
{
   RDD_OK,
   RDD_INVALID_ARGUMENT,
   RDD_INVALID_SCHEMA,
   RDD_DUPLICATE_NAME,
   RDD_INVALID_TEXT,
   RDD_TEXT_OVERFLOW,
   RDD_AREA_NOT_FOUND,
   RDD_AREA_IN_USE,
   RDD_FIELD_TYPE,
   RDD_READ_ONLY,
   RDD_NO_RECORD,
   RDD_INVALID_RECORD,
   RDD_UNSUPPORTED_FORMAT,
   RDD_CORRUPT_FILE,
   RDD_OPEN_ERROR,
   RDD_CREATE_ERROR,
   RDD_READ_ERROR,
   RDD_WRITE_ERROR,
   RDD_CLOSE_ERROR,
   RDD_LOCK_FAILED,
   RDD_RECORD_UNLOCKED,
   RDD_FIELD_OVERFLOW,
   RDD_INVALID_FIELD_VALUE,
   RDD_RECOVERY_REQUIRED,
   RDD_SHARED_OPERATION,
   RDD_NO_ORDER,
   RDD_CYCLIC_RELATION,
   RDD_UNSUPPORTED,
   RDD_NO_ALIAS,
   RDD_DUPLICATE_ALIAS,
   RDD_BAD_ALIAS,
   RDD_NO_DRIVER,
   RDD_APPEND_LOCK
} RddStatus;

enum
{
   RDD_MAX_AREA = 65535,
   RDD_MAX_NAME = 32,
   RDD_MAX_KEY = 256,
   RDD_MAX_EXPRESSION = 255,
   RDD_LOCK_WAIT = 10000,
   RDD_SHARING_VIOLATION = 32
};

/* ---------------------------------------------------------------------------------------------
   Types
   --------------------------------------------------------------------------------------------- */

typedef struct
{
   const char *name;
   xBool       standard;
   size_t      nameLength;
   int64_t     lockBase;
   int64_t     fileLockLength;
   int64_t     indexLock;
   int64_t     indexLockLength;
} RddDriver;

typedef struct
{
   char  *data;
   size_t length;
} RddText;

typedef struct
{
   char        type;
   const char *c;
   double      n;
   int         d;
   xBool       l;
} RddValue;

typedef struct
{
   char     name[ RDD_MAX_NAME + 1 ];
   char     type;
   uint16_t length;
   uint8_t  decimals;
   uint32_t offset;
} RddField;

typedef struct
{
   int      count;
   size_t   recordLength;
   RddField fields[];
} RddSchema;

typedef struct
{
   OrdCondOpts opts;
   char        forExpression[ RDD_MAX_EXPRESSION + 1 ];
   xBool       set;
} RddCondition;

typedef struct RddFile  RddFile;
typedef struct RddMemo  RddMemo;
typedef struct RddTable RddTable;
typedef struct RddIndex RddIndex;

typedef struct RddRelation RddRelation;

typedef struct RddArea
{
   struct RddArea  *next;
   RddRelation     *relations;
   int              number;
   const RddDriver *driver;
   char            *alias;
   RddSchema       *schema;
   DbField         *structure;
   RddTable        *table;
   RddIndex        *indexes;
   RddIndex        *order;
   RddCondition     condition;
   DbFor            filter;
   void            *filterData;
   char            *filterText;
   DbFor            locate;
   void            *locateData;
   char            *record;
   char            *scratch;
   char           **values;
   uint64_t         recNo;
   uint64_t         recordCount;
   xBool            bof;
   xBool            eof;
   xBool            found;
   xBool            deleted;
   xBool            dirty;
   xBool            appended;
   xBool            readOnly;
   xBool            shared;
} RddArea;

extern const RddDriver rddDriverDbfNtx;
extern const RddDriver rddDriverXdev;
extern const uint16_t  rddCollation[ 65536 ];

/* ---------------------------------------------------------------------------------------------
   Core (xdev-rdd-core.c)
   --------------------------------------------------------------------------------------------- */

xBool       rddUtf8Valid( const char *text, size_t length );
size_t      rddTextFit( const char *text, size_t length, size_t limit );
xBool       rddNameValid( const char *name, size_t length );
xBool       rddNameEqual( const char *left, const char *right );
void        rddNameCopy( char *destination, const char *source, size_t length );

RddStatus rddNumberParse( const char *data, size_t length, double *value );
RddStatus rddNumberFormat( double value, size_t width, size_t decimals, char *output );
xBool     rddDateValid( int date );

char   rddKeyType( const DbKey *key );
size_t rddKeyEncode( const RddValue *value, size_t length, size_t decimals, char *output );
void   rddKeyDecode( char type, const char *key, size_t length, RddValue *value, char *text );

RddStatus rddSchemaCreate( const RddDriver *driver, const DbField *fields, int count, RddSchema **result );
int       rddSchemaFind( const RddSchema *schema, const char *name );

RddStatus rddAreaDefine( RddArea *area, const DbField *fields, int count, uint64_t recordCount );
RddStatus rddAreaClose( RddArea *area );
RddStatus rddAreaFlush( RddArea *area );
RddStatus rddAreaCommit( RddArea *area );
RddStatus rddAreaRecordCount( RddArea *area, uint64_t *count );
RddStatus rddAreaGoTo( RddArea *area, uint64_t record );
RddStatus rddAreaGoTop( RddArea *area, xBool skipDeleted );
RddStatus rddAreaGoBottom( RddArea *area, xBool skipDeleted );
RddStatus rddAreaSkip( RddArea *area, int64_t records, xBool skipDeleted );
RddStatus rddAreaAppend( RddArea *area, xBool releaseLocks );
RddStatus rddAreaPack( RddArea *area, xBool zap );
xBool     rddAccept( RddArea *area, xBool skipDeleted );
RddStatus rddCheckWrite( RddArea *area );
RddStatus rddAreaDelete( RddArea *area, xBool deleted );
RddStatus rddAreaLock( RddArea *area, uint64_t record );
RddStatus rddAreaUnlock( RddArea *area, uint64_t record );

/* ---------------------------------------------------------------------------------------------
   Work areas and errors (xdev-rdd.c, xdev-rdd-error.c)
   --------------------------------------------------------------------------------------------- */

void      rddKeyValue( RddArea *area, const DbKey *key, char *record, uint64_t recNo, RddValue *value );
xBool     rddConditionEval( RddArea *area, DbFor condition, void *data );
xBool     rddRecordCondition( RddArea *area, DbFor condition, void *data, char *record, uint64_t recNo );
RddStatus rddRelationsMove( RddArea *area );
xBool     rddRaise( RddStatus status, const char *subSystem, int subCode, const char *operation, const char *filename, int osCode, xBool canRetry, int tries );

/* ---------------------------------------------------------------------------------------------
   DBF table (xdev-rdd-table.c)
   --------------------------------------------------------------------------------------------- */

xBool           rddLockWait( RddFile *file, int64_t offset, int64_t length, xBool shared, int wait );
RddStatus       rddTableCreate( const RddDriver *driver, const char *path, const RddSchema *schema );
RddStatus       rddTableOpen( RddArea *area, const char *path, xBool shared, xBool readOnly );
RddStatus       rddTableClose( RddArea *area );
RddStatus       rddTableSync( RddArea *area );
RddMemo        *rddTableMemo( RddArea *area );
RddStatus       rddTableCount( RddArea *area, uint64_t *count );
RddStatus       rddTableCheckWrite( RddArea *area, uint64_t record );
RddStatus       rddTableRead( RddArea *area, uint64_t record, char *buffer );
RddStatus       rddTableWrite( RddArea *area, uint64_t record, const char *buffer );
RddStatus       rddTableAppend( RddArea *area, const char *buffer, uint64_t *record, xBool releaseLocks );
RddStatus       rddTableLock( RddArea *area, uint64_t record );
RddStatus       rddTableUnlock( RddArea *area, uint64_t record );
const uint64_t *rddTableLocks( RddArea *area, int *count );
xBool           rddTableExclusive( RddArea *area );
int             rddTableHeaderLength( RddArea *area );
int             rddTableUpdated( RddArea *area );
RddStatus       rddTablePack( RddArea *area );
RddStatus       rddTableZap( RddArea *area );

/* ---------------------------------------------------------------------------------------------
   NTX indexes (xdev-rdd-ntx.c)
   --------------------------------------------------------------------------------------------- */

RddStatus   rddOrderCreate( RddArea *area, const char *path, const char *name, const char *expression, const DbKey *key, xBool unique, const RddCondition *condition );
RddStatus   rddOrderOpen( RddArea *area, const char *path, const DbKey *key );
void        rddOrderCloseAll( RddArea *area );
int         rddOrderCount( RddArea *area );
RddIndex   *rddOrderAt( RddArea *area, int position );
int         rddOrderPosition( RddArea *area, const RddIndex *index );
const char *rddOrderName( const RddIndex *index );
const char *rddOrderBag( const RddIndex *index );
const char *rddOrderExpression( const RddIndex *index );
const char *rddOrderFor( const RddIndex *index );
xBool       rddOrderUnique( const RddIndex *index );
xBool       rddOrderDescend( RddIndex *index, int newDescend );
RddStatus   rddOrderRebuild( RddArea *area, const RddCondition *condition );
RddStatus   rddOrderCommit( RddArea *area );
RddStatus   rddOrderPrepare( RddArea *area );
RddStatus   rddOrderApply( RddArea *area );
RddStatus   rddOrderKeyChange( RddArea *area, RddIndex *index, xBool adding, xBool *done );
RddStatus   rddOrderBoundary( RddArea *area, xBool bottom, xBool skipDeleted );
RddStatus   rddOrderSkip( RddArea *area, int64_t records, xBool skipDeleted );
RddStatus   rddOrderSkipUnique( RddArea *area, xBool backwards, xBool skipDeleted );
RddStatus   rddOrderSeek( RddArea *area, const RddValue *value, xBool softSeek, xBool last, xBool skipDeleted );
RddStatus   rddOrderScope( RddArea *area, int scope, const RddValue *value, RddValue *previous, char *text );
RddStatus   rddOrderKeyCount( RddArea *area, RddIndex *index, uint64_t *count );
RddStatus   rddOrderKeyNo( RddArea *area, RddIndex *index, uint64_t *number );
void        rddOrderKeyValue( RddArea *area, RddValue *value, char *text );

/* ---------------------------------------------------------------------------------------------
   DBT memo (xdev-rdd-memo.c)
   --------------------------------------------------------------------------------------------- */

RddStatus rddMemoCreate( const RddDriver *driver, const char *path );
RddStatus rddMemoOpen( const RddDriver *driver, const char *path, xBool shared, xBool readOnly, RddMemo **result );
RddStatus rddMemoClose( RddMemo *memo );
RddStatus rddMemoSync( RddMemo *memo );
RddStatus rddMemoZap( RddMemo *memo );
RddFile  *rddMemoFile( RddMemo *memo );
RddStatus rddMemoRead( RddMemo *memo, const char *pointer, RddText *result );
RddStatus rddMemoWrite( RddMemo *memo, const char *data, size_t length, char *pointer );

/* ---------------------------------------------------------------------------------------------
   System layer (src/win32/, src/posix/)
   --------------------------------------------------------------------------------------------- */

RddFile *rddSysFileOpen( const char *path, xBool shared, xBool readOnly );
RddFile *rddSysFileCreate( const char *path );
xBool    rddSysFileExists( const char *path );
int      rddSysError( void );
xBool    rddSysFileDelete( const char *path );
xBool    rddSysFileClose( RddFile *file );
xBool    rddSysFileReadAt( RddFile *file, void *buffer, size_t length, int64_t offset );
xBool    rddSysFileWriteAt( RddFile *file, const void *buffer, size_t length, int64_t offset );
int64_t  rddSysFileSize( RddFile *file );
xBool    rddSysFileTrunc( RddFile *file, int64_t size );
xBool    rddSysFileCommit( RddFile *file );
xBool    rddSysFileLock( RddFile *file, int64_t offset, int64_t length, xBool shared );
xBool    rddSysFileUnlock( RddFile *file, int64_t offset, int64_t length );
void     rddSysSleep( int milliseconds );

#endif /* XDEV_RDD_INTERNAL_H */
