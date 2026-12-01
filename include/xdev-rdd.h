/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd.h
 *
 */

#ifndef XDEV_RDD_H
#define XDEV_RDD_H

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#ifndef XBOOL_DEFINED
   #define XBOOL_DEFINED
   typedef enum xBool
   {
      F = 0,
      T = ( ! 0 )
   } xBool;
#endif

/* ---------------------------------------------------------------------------------------------
   Macros
   --------------------------------------------------------------------------------------------- */

#define NIL ( -2147483647 - 1 )
#define IIF( condition, trueValue, falseValue ) ( ( condition ) ? ( trueValue ) : ( falseValue ) )
#define UNUSED( n ) ( ( void )( n ) )
#define MAX( left, right ) IIF( ( left ) > ( right ), left, right )
#define MIN( left, right ) IIF( ( left ) < ( right ), left, right )

#define TOPSCOPE           0
#define BOTTOMSCOPE        1

#define RDT_FULL           1
#define RDT_TRANSFER       2
#define RDT_HIDDEN         255

#define FILEGET_OVERWRITE  0
#define FILEGET_APPEND     1

#define _SET_PATH          6
#define _SET_DEFAULT       7
#define _SET_EXCLUSIVE     8
#define _SET_SOFTSEEK      9
#define _SET_UNIQUE       10
#define _SET_DELETED      11

#define ES_WHOCARES        0
#define ES_WARNING         1
#define ES_ERROR           2
#define ES_CATASTROPHIC    3

#define EG_ARG             1
#define EG_BOUND           2
#define EG_STROVERFLOW     3
#define EG_NUMOVERFLOW     4
#define EG_ZERODIV         5
#define EG_NUMERR          6
#define EG_SYNTAX          7
#define EG_COMPLEXITY      8
#define EG_MEM            11
#define EG_NOFUNC         12
#define EG_NOMETHOD       13
#define EG_NOVAR          14
#define EG_NOALIAS        15
#define EG_NOVARMETHOD    16
#define EG_BADALIAS       17
#define EG_DUPALIAS       18
#define EG_CREATE         20
#define EG_OPEN           21
#define EG_CLOSE          22
#define EG_READ           23
#define EG_WRITE          24
#define EG_PRINT          25
#define EG_UNSUPPORTED    30
#define EG_LIMIT          31
#define EG_CORRUPTION     32
#define EG_DATATYPE       33
#define EG_DATAWIDTH      34
#define EG_NOTABLE        35
#define EG_NOORDER        36
#define EG_SHARED         37
#define EG_UNLOCKED       38
#define EG_READONLY       39
#define EG_APPENDLOCK     40
#define EG_LOCK           41

/* ---------------------------------------------------------------------------------------------
   Types
   --------------------------------------------------------------------------------------------- */

typedef xBool ( *DbFor )( void *data );
typedef void ( *DbAction )( void *data );

typedef const char *( *DbKeyC )( void *data );
typedef double ( *DbKeyN )( void *data );
typedef int ( *DbKeyD )( void *data );
typedef xBool ( *DbKeyL )( void *data );

typedef struct
{
   const char *name;
   char        type;
   int         length;
   int         decimals;
} DbField;

typedef struct
{
   DbKeyC c;
   DbKeyN n;
   DbKeyD d;
   DbKeyL l;
   int    length;
   int    decimals;
   DbFor  forCondition;
   void  *cargo;
} DbKey;

typedef struct
{
   DbFor  forCondition;
   DbFor  whileCondition;
   int    next;
   int    record;
   xBool  rest;
   void  *cargo;
} DbScopeOpts;

typedef struct
{
   const char *forExpression;
   DbFor       forCondition;
   xBool       all;
   DbFor       whileCondition;
   DbFor       eval;
   int         every;
   int         start;
   int         next;
   int         record;
   xBool       rest;
   xBool       descending;
   xBool       additive;
   xBool       useCurrent;
   xBool       custom;
   xBool       noOptimize;
   void       *cargo;
} OrdCondOpts;

typedef struct
{
   int         genCode;
   int         subCode;
   const char *subSystem;
   const char *description;
   const char *operation;
   const char *filename;
   int         osCode;
   int         severity;
   int         tries;
   xBool       canDefault;
   xBool       canRetry;
   xBool       canSubstitute;
   void       *cargo;
} Error;

typedef xBool ( *ErrorHandler )( Error *error );

/* ---------------------------------------------------------------------------------------------
   Drivers, settings and errors
   --------------------------------------------------------------------------------------------- */

const char  **RddList( int rddType );
const char   *RddName( void );
const char   *RddSetDefault( const char *driver );
const char   *DbSetDriver( const char *driver );
int           RddSet( int specifier, int value );
const char   *RddSetC( int specifier, const char *value );
ErrorHandler  ErrorBlock( ErrorHandler handler );
xBool         NetErr( int newError );

/* ---------------------------------------------------------------------------------------------
   Tables and work areas
   --------------------------------------------------------------------------------------------- */

void           DbCreate( const char *database, const DbField *fields, int count, const char *driver );
void           DbUseArea( xBool newArea, const char *driver, const char *name, const char *alias, int shared, xBool readOnly );
void           DbCloseArea( void );
void           DbCloseAll( void );
void           DbCommit( void );
void           DbCommitAll( void );
void           DbSelectAreaC( const char *alias );
void           DbSelectAreaN( int area );
int            Select( const char *alias );
const char    *Alias( int area );
const char    *Dbf( void );
xBool          Used( void );
const DbField *DbStruct( void );
int            AFields( const char **names, char *types, int *widths, int *decimals );
int            FCount( void );
int            Header( void );
int            RecSize( void );
int            LUpdate( void );

/* ---------------------------------------------------------------------------------------------
   Records
   --------------------------------------------------------------------------------------------- */

void        DbGoTop( void );
void        DbGoBottom( void );
void        DbGoto( int record );
void        DbSkip( int records );
xBool       Bof( void );
xBool       Eof( void );
xBool       Found( void );
int         RecNo( void );
int         LastRec( void );
int         RecCount( void );
void        DbAppend( int releaseRecLocks );
void        DbDelete( void );
void        DbRecall( void );
xBool       Deleted( void );
void        DbSetFilter( DbFor condition, void *cargo, const char *expression );
void        DbClearFilter( void );
const char *DbFilter( void );
void        DbEval( DbAction block, const DbScopeOpts *scope );

/* ---------------------------------------------------------------------------------------------
   Fields
   --------------------------------------------------------------------------------------------- */

const char *FieldName( int position );
int         FieldPos( const char *name );
const char *FieldGetC( int field );
double      FieldGetN( int field );
int         FieldGetD( int field );
xBool       FieldGetL( int field );
const char *FieldPutC( int field, const char *value );
double      FieldPutN( int field, double value );
int         FieldPutD( int field, int value );
xBool       FieldPutL( int field, xBool value );
xBool       DbFileGet( int field, const char *targetFile, int mode );
xBool       DbFilePut( int field, const char *sourceFile );

/* ---------------------------------------------------------------------------------------------
   Locks
   --------------------------------------------------------------------------------------------- */

xBool       RLock( void );
xBool       FLock( void );
xBool       DbRLock( int record );
void        DbRUnlock( int record );
const int  *DbRLockList( void );
void        DbUnlock( void );
void        DbUnlockAll( void );

/* ---------------------------------------------------------------------------------------------
   Relations
   --------------------------------------------------------------------------------------------- */

void        DbSetRelationC( const char *alias, const DbKey *key, const char *expression );
void        DbSetRelationN( int area, const DbKey *key, const char *expression );
void        DbClearRelation( void );
const char *DbRelation( int relation );
int         DbRSelect( int relation );

/* ---------------------------------------------------------------------------------------------
   Indexes
   --------------------------------------------------------------------------------------------- */

void        DbCreateIndex( const char *indexName, const char *keyExpr, const DbKey *key, int unique );
void        DbSetIndex( const char *orderBagName, const DbKey *key );
void        DbClearIndex( void );
void        DbReindex( void );
void        DbSetOrder( int order );
int         IndexOrd( void );
const char *IndexKey( int order );
const char *IndexExt( void );

xBool       DbSeekC( const char *key, int softSeek, xBool last );
xBool       DbSeekN( double key, int softSeek, xBool last );
xBool       DbSeekD( int key, int softSeek, xBool last );
xBool       DbSeekL( xBool key, int softSeek, xBool last );

xBool       OrdCondSet( const OrdCondOpts *opts );
void        OrdCreate( const char *orderBagName, const char *orderName, const char *expKey, const DbKey *key, int unique );
void        OrdListAdd( const char *orderBagName, const char *orderName, const DbKey *key );
void        OrdListClear( void );
void        OrdListRebuild( void );
const char *OrdSetFocusC( const char *orderName, const char *orderBagName );
const char *OrdSetFocusN( int order, const char *orderBagName );
const char *OrdName( int order, const char *orderBagName );
int         OrdNumber( const char *orderName, const char *orderBagName );
const char *OrdBagExt( void );
const char *OrdBagNameC( const char *orderName );
const char *OrdBagNameN( int order );
const char *OrdKeyC( const char *orderName, const char *orderBagName );
const char *OrdKeyN( int order, const char *orderBagName );
const char *OrdForC( const char *orderName, const char *orderBagName );
const char *OrdForN( int order, const char *orderBagName );
xBool       OrdDescendC( const char *orderName, const char *orderBagName, int newDescend );
xBool       OrdDescendN( int order, const char *orderBagName, int newDescend );
xBool       OrdIsUniqueC( const char *orderName, const char *orderBagName );
xBool       OrdIsUniqueN( int order, const char *orderBagName );
xBool       OrdKeyAddC( const char *orderName, const char *orderBagName );
xBool       OrdKeyAddN( int order, const char *orderBagName );
int         OrdKeyCountC( const char *orderName, const char *orderBagName );
int         OrdKeyCountN( int order, const char *orderBagName );
xBool       OrdKeyDelC( const char *orderName, const char *orderBagName );
xBool       OrdKeyDelN( int order, const char *orderBagName );
int         OrdKeyNoC( const char *orderName, const char *orderBagName );
int         OrdKeyNoN( int order, const char *orderBagName );
xBool       OrdKeyGoto( int keyNo );
xBool       OrdSkipUnique( int direction );

const char *OrdKeyValC( void );
double      OrdKeyValN( void );
int         OrdKeyValD( void );
xBool       OrdKeyValL( void );

const char *OrdScopeC( int scope, const char *value );
double      OrdScopeN( int scope, double value );
int         OrdScopeD( int scope, int value );
int         OrdScopeL( int scope, int value );

/* ---------------------------------------------------------------------------------------------
   Commands
   --------------------------------------------------------------------------------------------- */

void        DbPack( void );
void        DbZap( void );
void        DbLocate( const DbScopeOpts *scope );
void        DbContinue( void );
void        DbCopy( const char *file, const char **fields, int count, const DbScopeOpts *scope, const char *driver );
void        DbApp( const char *file, const char **fields, int count, const DbScopeOpts *scope, const char *driver );

#ifdef __cplusplus
}
#endif

#endif /* XDEV_RDD_H */
