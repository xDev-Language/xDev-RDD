/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd.c
 *
 */

#include "xdev-rdd-internal.h"

typedef struct
{
   RddArea *action;
   int      selected;
   char    *record;
   uint64_t recNo;
   xBool    deleted;
   xBool    bof;
   xBool    eof;
} RddContext;

typedef RddStatus ( *RddVisit )( RddArea *area, void *context );

typedef struct
{
   DbAction block;
   void    *cargo;
} RddEval;

typedef struct
{
   RddArea     *target;
   const char **fields;
   int          count;
} RddCopy;

struct RddRelation
{
   RddRelation *next;
   RddArea     *child;
   DbKey        key;
   char        *expression;
};

static RddArea                *areas;
static RddArea                *actionArea;
static int                     selectedArea = 1;
static xBool                   netErr;
static xBool                   atExit;
static const RddDriver *const  drivers[] = { &rddDriverDbfNtx, &rddDriverXdev };
static const char             *driverList[] = { "DBFNTX", "XDEV", NULL };
static const char             *emptyList[] = { NULL };
static const RddDriver        *defaultDriver = &rddDriverDbfNtx;
static int                     settings[ _SET_DELETED + 1 ] = { [ _SET_EXCLUSIVE ] = T };
static char                   *settingText[ _SET_DEFAULT + 1 ];
static char                   *settingOld[ _SET_DEFAULT + 1 ];
static int                    *lockList;
static char                    keyText[ RDD_MAX_KEY + 1 ];
static char                    scopeText[ RDD_MAX_KEY + 1 ];

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static char *copyText( const char *text )
{
   size_t length = strlen( text ) + 1;

   return memcpy( malloc( length ), text, length );
}

static xBool isSet( int specifier )
{
   return settings[ specifier ] != 0;
}

static const char *baseName( const char *path )
{
   const char *base = path;

   for( ; *path != 0; ++path )
   {
      if( *path == '/' || *path == '\\' || *path == ':' )
         base = path + 1;
   }

   return base;
}

static xBool hasPath( const char *file )
{
   return strpbrk( file, "/\\:" ) != NULL;
}

static char *withExtension( const char *file, const char *extension )
{
   size_t length = strlen( file );
   char  *path = malloc( length + 5 );

   memcpy( path, file, length + 1 );
   if( strchr( baseName( file ), '.' ) == NULL )
      memcpy( path + length, extension, 5 );

   return path;
}

static char *joinPath( const char *directory, const char *file )
{
   size_t length = strlen( directory );
   xBool  separator = length > 0 && strchr( "/\\:", directory[ length - 1 ] ) == NULL;
   size_t size = length + separator + strlen( file ) + 1;
   char  *path = malloc( size );

   snprintf( path, size, "%s%s%s", directory, IIF( separator, "/", "" ), file );

   return path;
}

static char *createPath( const char *file, const char *extension )
{
   char *name = withExtension( file, extension );
   char *path;

   if( hasPath( name ) || settingText[ _SET_DEFAULT ] == NULL || *settingText[ _SET_DEFAULT ] == 0 )
      return name;
   path = joinPath( settingText[ _SET_DEFAULT ], name );
   free( name );

   return path;
}

static char *openPath( const char *file, const char *extension )
{
   char       *path = createPath( file, extension );
   const char *list = IIF( settingText[ _SET_PATH ] != NULL, settingText[ _SET_PATH ], "" );
   char       *name;
   char       *directory;
   char       *candidate;
   size_t      length;

   if( hasPath( file ) || rddSysFileExists( path ) )
      return path;
   name = withExtension( file, extension );
   while( *list != 0 )
   {
      length = strcspn( list, ",;" );
      if( length > 0 )
      {
         directory = malloc( length + 1 );
         memcpy( directory, list, length );
         directory[ length ] = 0;
         candidate = joinPath( directory, name );
         free( directory );
         if( rddSysFileExists( candidate ) )
         {
            free( name );
            free( path );
            return candidate;
         }
         free( candidate );
      }
      list += length + ( list[ length ] != 0 );
   }
   free( name );

   return path;
}

static char *aliasFromFile( const char *file )
{
   const char *base = baseName( file );
   size_t      length = MIN( strcspn( base, "." ), ( size_t )RDD_MAX_NAME );
   char       *alias = malloc( length + 1 );
   size_t      i;

   rddNameCopy( alias, base, length );
   for( i = 0; i < length; ++i )
   {
      char value = alias[ i ];

      if( value != '_' && ! ( value >= 'A' && value <= 'Z' ) && ! ( i != 0 && value >= '0' && value <= '9' ) )
         alias[ i ] = '_';
   }

   return alias;
}

static const RddDriver *findDriver( const char *name )
{
   size_t i;

   if( name == NULL || *name == 0 )
      return defaultDriver;
   for( i = 0; i < sizeof( drivers ) / sizeof( drivers[ 0 ] ); ++i )
   {
      if( rddNameEqual( drivers[ i ]->name, name ) )
         return drivers[ i ];
   }

   return NULL;
}

static RddArea *findArea( int number )
{
   RddArea *area = areas;

   if( actionArea != NULL && actionArea->number == number )
      return actionArea;

   while( area != NULL && area->number != number )
      area = area->next;

   return area;
}

static RddArea *findAlias( const char *alias )
{
   RddArea *area = areas;

   while( area != NULL && ! rddNameEqual( area->alias, alias ) )
      area = area->next;

   return area;
}

static xBool aliasNumber( const char *alias, int *number )
{
   RddArea *area;
   char     first;
   xBool    single;

   while( *alias == ' ' )
      ++alias;
   first = ( char )IIF( *alias >= 'a' && *alias <= 'z', *alias - 'a' + 'A', *alias );
   single = first != 0 && ( alias[ 1 ] == 0 || alias[ 1 ] == ' ' );
   if( first >= '0' && first <= '9' )
   {
      *number = atoi( alias );
      return T;
   }
   if( single && first >= 'A' && first <= 'K' )
   {
      *number = first - 'A' + 1;
      return T;
   }
   if( single && first == 'M' )
   {
      *number = RDD_MAX_AREA;
      return T;
   }
   area = findAlias( alias );
   *number = IIF( area != NULL, area->number, 0 );

   return area != NULL;
}

static int freeAreaNumber( void )
{
   RddArea *area;
   int      number = 1;

   for( area = areas; area != NULL && area->number == number; area = area->next )
      ++number;

   return IIF( number <= RDD_MAX_AREA, number, 0 );
}

static void selectNumber( int number )
{
   selectedArea = IIF( number < 1 || number > RDD_MAX_AREA, freeAreaNumber(), number );
}

static void insert( RddArea *area )
{
   RddArea **position = &areas;

   while( *position != NULL && ( *position )->number < area->number )
      position = &( *position )->next;

   area->next = *position;
   *position = area;
}

static void unlinkArea( RddArea *area )
{
   RddArea **position = &areas;

   while( *position != area )
      position = &( *position )->next;

   *position = area->next;
}

static RddArea *quietArea( void )
{
   return findArea( selectedArea );
}

static RddArea *usedArea( const char *operation )
{
   RddArea *area = findArea( selectedArea );

   if( area == NULL )
      rddRaise( RDD_AREA_NOT_FOUND, defaultDriver->name, 0, operation, NULL, 0, F, 0 );

   return area;
}

static xBool check( RddStatus status, RddArea *area, const char *operation )
{
   if( status != RDD_OK )
      rddRaise( status, IIF( area != NULL, area->driver->name, defaultDriver->name ), 0, operation, NULL, 0, F, 0 );

   return status == RDD_OK;
}

static RddField *fieldAt( RddArea *area, int field )
{
   if( area == NULL || field < 1 || field > area->schema->count )
      return NULL;

   return &area->schema->fields[ field - 1 ];
}

static RddField *typedField( RddArea *area, int field, char type )
{
   RddField *item = fieldAt( area, field );

   if( item != NULL && item->type != type && ! ( type == 'C' && item->type == 'M' ) )
   {
      rddRaise( RDD_FIELD_TYPE, area->driver->name, 0, item->name, NULL, 0, F, 0 );
      return NULL;
   }

   return item;
}

static RddStatus store( RddArea *area, const RddField *field, const char *data )
{
   RddStatus status = rddCheckWrite( area );

   if( status == RDD_OK )
   {
      memcpy( area->record + field->offset, data, field->length );
      area->dirty = T;
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Program callbacks for a record
   --------------------------------------------------------------------------------------------- */

static void enterContext( RddArea *area, char *record, uint64_t recNo, RddContext *saved )
{
   saved->action = actionArea;
   saved->selected = selectedArea;
   saved->record = area->record;
   saved->recNo = area->recNo;
   saved->deleted = area->deleted;
   saved->bof = area->bof;
   saved->eof = area->eof;
   actionArea = area;
   selectedArea = area->number;
   if( record != area->record )
   {
      area->record = record;
      area->recNo = recNo;
      area->deleted = record[ 0 ] == '*';
      area->bof = F;
      area->eof = F;
   }
}

static void leaveContext( RddArea *area, const RddContext *saved )
{
   area->record = saved->record;
   area->recNo = saved->recNo;
   area->deleted = saved->deleted;
   area->bof = saved->bof;
   area->eof = saved->eof;
   selectedArea = saved->selected;
   actionArea = saved->action;
}

void rddKeyValue( RddArea *area, const DbKey *key, char *record, uint64_t recNo, RddValue *value )
{
   RddContext saved;

   memset( value, 0, sizeof( RddValue ) );
   value->type = rddKeyType( key );
   value->c = "";
   enterContext( area, record, recNo, &saved );
   switch( value->type )
   {
   case 'C':
      value->c = key->c( key->cargo );
      break;

   case 'N':
      value->n = key->n( key->cargo );
      break;

   case 'D':
      value->d = key->d( key->cargo );
      break;

   case 'L':
      value->l = key->l( key->cargo );
      break;
   }
   leaveContext( area, &saved );
}

xBool rddRecordCondition( RddArea *area, DbFor condition, void *data, char *record, uint64_t recNo )
{
   RddContext saved;
   xBool      result;

   enterContext( area, record, recNo, &saved );
   result = condition( data );
   leaveContext( area, &saved );

   return result;
}

xBool rddConditionEval( RddArea *area, DbFor condition, void *data )
{
   return rddRecordCondition( area, condition, data, area->record, area->recNo );
}

static RddStatus scopeEval( RddArea *area, const DbScopeOpts *scope, RddVisit visit, void *context )
{
   DbScopeOpts all;
   int         remaining;
   xBool       deleted = isSet( _SET_DELETED );
   RddStatus   status = RDD_OK;

   if( scope == NULL )
   {
      memset( &all, 0, sizeof( all ) );
      scope = &all;
   }
   remaining = scope->next;
   if( scope->record > 0 )
      status = rddAreaGoTo( area, ( uint64_t )scope->record );
   else if( scope->next < 0 )
      return RDD_OK;
   else if( scope->next == 0 && scope->whileCondition == NULL && ! scope->rest )
      status = rddAreaGoTop( area, deleted );
   while( status == RDD_OK && ! area->eof )
   {
      if( scope->whileCondition != NULL && ! rddConditionEval( area, scope->whileCondition, scope->cargo ) )
         break;
      if( scope->forCondition == NULL || rddConditionEval( area, scope->forCondition, scope->cargo ) )
         status = visit( area, context );
      if( status != RDD_OK || scope->record > 0 || ( scope->next > 0 && --remaining < 1 ) )
         break;
      status = rddAreaSkip( area, 1, deleted );
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Relations
   --------------------------------------------------------------------------------------------- */

RddStatus rddRelationsMove( RddArea *area )
{
   RddRelation *relation;
   RddValue     value;
   RddStatus    status = RDD_OK;

   for( relation = area->relations; status == RDD_OK && relation != NULL; relation = relation->next )
   {
      if( area->eof )
         status = rddAreaGoTo( relation->child, 0 );
      else
      {
         rddKeyValue( area, &relation->key, area->record, area->recNo, &value );
         if( relation->child->order != NULL )
            status = rddOrderSeek( relation->child, &value, F, F, isSet( _SET_DELETED ) );
         else if( value.type == 'N' )
            status = rddAreaGoTo( relation->child, ( uint64_t )MAX( value.n, 0 ) );
         else
            status = RDD_FIELD_TYPE;
      }
   }

   return status;
}

static xBool reaches( RddArea *from, RddArea *target )
{
   RddRelation *relation;

   if( from == target )
      return T;
   for( relation = from->relations; relation != NULL; relation = relation->next )
   {
      if( reaches( relation->child, target ) )
         return T;
   }

   return F;
}

static void relationFree( RddRelation *relation )
{
   free( relation->expression );
   free( relation );
}

static void relationsFree( RddArea *area )
{
   RddRelation *relation;

   while( area->relations != NULL )
   {
      relation = area->relations;
      area->relations = relation->next;
      relationFree( relation );
   }
}

static void unrelate( RddArea *area )
{
   RddArea      *parent;
   RddRelation **position;
   RddRelation  *relation;

   for( parent = areas; parent != NULL; parent = parent->next )
   {
      position = &parent->relations;
      while( *position != NULL )
      {
         relation = *position;
         if( relation->child == area )
         {
            *position = relation->next;
            relationFree( relation );
         }
         else
            position = &relation->next;
      }
   }
   relationsFree( area );
}

static RddRelation *relationAt( int number )
{
   RddArea     *area = quietArea();
   RddRelation *relation = IIF( area != NULL, area->relations, NULL );

   while( relation != NULL && --number > 0 )
      relation = relation->next;

   return IIF( number == 0, relation, NULL );
}

static void setRelation( RddArea *area, RddArea *child, const DbKey *key, const char *expression )
{
   RddRelation  *relation;
   RddRelation **position;

   if( rddKeyType( key ) == 0 )
   {
      rddRaise( RDD_INVALID_ARGUMENT, area->driver->name, 1004, "DBSETRELATION", NULL, 0, F, 0 );
      return;
   }
   if( reaches( child, area ) )
   {
      rddRaise( RDD_CYCLIC_RELATION, area->driver->name, 0, "DBSETRELATION", NULL, 0, F, 0 );
      return;
   }
   relation = calloc( 1, sizeof( RddRelation ) );
   relation->child = child;
   relation->key = *key;
   relation->expression = copyText( IIF( expression != NULL, expression, "" ) );
   position = &area->relations;
   while( *position != NULL )
      position = &( *position )->next;
   *position = relation;
   check( rddRelationsMove( area ), area, "DBSETRELATION" );
}

/* ---------------------------------------------------------------------------------------------
   Copying records between tables
   --------------------------------------------------------------------------------------------- */

static RddStatus temporary( const char *path, const RddDriver *driver, xBool readOnly, RddArea **result )
{
   RddArea  *area = calloc( 1, sizeof( RddArea ) );
   RddStatus status;

   area->alias = copyText( IIF( readOnly, "APPEND", "COPY" ) );
   area->driver = driver;
   area->readOnly = readOnly;
   area->shared = readOnly;
   status = rddTableOpen( area, path, readOnly, readOnly );
   if( status == RDD_OK )
      *result = area;
   else
      rddAreaClose( area );

   return status;
}

static RddStatus copyField( RddArea *source, const RddField *from, RddArea *target, const RddField *to )
{
   char     *input = source->record + from->offset;
   char     *output = target->record + to->offset;
   char      pointer[ 10 ];
   RddText   text;
   double    number;
   size_t    stored;
   RddStatus status = RDD_OK;

   if( from->type != to->type )
      return RDD_OK;
   if( from->type == 'M' || from->type == 'P' )
   {
      status = rddMemoRead( rddTableMemo( source ), input, &text );
      memset( pointer, ' ', sizeof( pointer ) );
      if( status == RDD_OK )
      {
         status = rddMemoWrite( rddTableMemo( target ), text.data, text.length, pointer );
         free( text.data );
      }
      if( status == RDD_OK )
         memcpy( output, pointer, sizeof( pointer ) );
   }
   else if( from->type == 'N' && ( from->length != to->length || from->decimals != to->decimals ) )
   {
      status = rddNumberParse( input, from->length, &number );
      if( status == RDD_OK )
         status = rddNumberFormat( number, to->length, to->decimals, output );
      if( status == RDD_FIELD_OVERFLOW )
      {
         memset( output, '*', to->length );
         status = RDD_OK;
      }
   }
   else
   {
      stored = rddTextFit( input, from->length, to->length );
      memcpy( output, input, stored );
      memset( output + stored, ' ', to->length - stored );
   }

   return status;
}

static xBool listed( const char *name, const char **fields, int count )
{
   int i;

   if( fields == NULL || count <= 0 )
      return T;
   for( i = 0; i < count; ++i )
   {
      if( rddNameEqual( fields[ i ], name ) )
         return T;
   }

   return F;
}

static RddStatus transfer( RddArea *source, RddArea *target, const char **fields, int count )
{
   RddStatus status = rddAreaAppend( target, T );
   RddField *to;
   int       position;
   int       i;

   for( i = 0; status == RDD_OK && i < target->schema->count; ++i )
   {
      to = &target->schema->fields[ i ];
      position = rddSchemaFind( source->schema, to->name );
      if( position != 0 && listed( to->name, fields, count ) )
         status = copyField( source, &source->schema->fields[ position - 1 ], target, to );
   }
   if( status == RDD_OK )
   {
      target->record[ 0 ] = source->record[ 0 ];
      target->deleted = source->deleted;
      target->dirty = T;
   }

   return status;
}

static RddStatus copyVisit( RddArea *area, void *context )
{
   return transfer( area, context, NULL, 0 );
}

static RddStatus appendVisit( RddArea *area, void *context )
{
   RddCopy *copy = context;

   return transfer( area, copy->target, copy->fields, copy->count );
}

static RddStatus evalVisit( RddArea *area, void *context )
{
   RddEval *eval = context;

   UNUSED( area );
   eval->block( eval->cargo );

   return RDD_OK;
}

static RddStatus copySchema( const RddDriver *driver, RddArea *area, const char **fields, int count, RddSchema **schema )
{
   DbField  *list = malloc( ( size_t )MAX( count, area->schema->count ) * sizeof( DbField ) );
   RddField *field;
   int       used = 0;
   int       position;
   int       i;
   RddStatus status;

   for( i = 0; i < IIF( fields == NULL || count <= 0, area->schema->count, count ); ++i )
   {
      position = IIF( fields == NULL || count <= 0, i + 1, rddSchemaFind( area->schema, fields[ i ] ) );
      if( position != 0 )
      {
         field = &area->schema->fields[ position - 1 ];
         list[ used ].name = field->name;
         list[ used ].type = field->type;
         list[ used ].length = field->length;
         list[ used ].decimals = field->decimals;
         ++used;
      }
   }
   status = rddSchemaCreate( driver, list, used, schema );
   free( list );

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Drivers, settings and errors
   --------------------------------------------------------------------------------------------- */

const char **RddList( int rddType )
{
   return IIF( rddType == NIL || rddType == RDT_FULL, driverList, emptyList );
}

const char *RddName( void )
{
   RddArea *area = usedArea( "RDDNAME" );

   return IIF( area != NULL, area->driver->name, "" );
}

const char *RddSetDefault( const char *driver )
{
   const char      *previous = defaultDriver->name;
   const RddDriver *found;

   if( driver == NULL )
      return previous;
   found = findDriver( driver );
   if( found == NULL )
      rddRaise( RDD_NO_DRIVER, defaultDriver->name, 0, "RDDSETDEFAULT", NULL, 0, F, 0 );
   else
      defaultDriver = found;

   return previous;
}

const char *DbSetDriver( const char *driver )
{
   return RddSetDefault( driver );
}

int RddSet( int specifier, int value )
{
   int previous;

   if( specifier != _SET_EXCLUSIVE && specifier != _SET_SOFTSEEK && specifier != _SET_UNIQUE && specifier != _SET_DELETED )
      return NIL;
   previous = settings[ specifier ];
   if( value != NIL )
      settings[ specifier ] = IIF( value != 0, T, F );

   return previous;
}

const char *RddSetC( int specifier, const char *value )
{
   if( specifier != _SET_PATH && specifier != _SET_DEFAULT )
      return "";
   if( value == NULL )
      return IIF( settingText[ specifier ] != NULL, settingText[ specifier ], "" );
   free( settingOld[ specifier ] );
   settingOld[ specifier ] = settingText[ specifier ];
   settingText[ specifier ] = copyText( value );

   return IIF( settingOld[ specifier ] != NULL, settingOld[ specifier ], "" );
}

xBool NetErr( int newError )
{
   xBool previous = netErr;

   if( newError != NIL )
      netErr = newError != 0;

   return previous;
}

/* ---------------------------------------------------------------------------------------------
   Tables and work areas
   --------------------------------------------------------------------------------------------- */

void DbCreate( const char *database, const DbField *fields, int count, const char *driver )
{
   const RddDriver *rdd = findDriver( driver );
   RddSchema  *schema = NULL;
   char       *path;
   int         tries = 0;
   RddStatus   status;

   if( rdd == NULL )
   {
      rddRaise( RDD_NO_DRIVER, defaultDriver->name, 0, "DBCREATE", NULL, 0, F, 0 );
      return;
   }
   status = rddSchemaCreate( rdd, fields, count, &schema );
   if( status != RDD_OK )
   {
      rddRaise( status, rdd->name, 0, "DBCREATE", NULL, 0, F, 0 );
      return;
   }
   path = createPath( database, ".dbf" );
   for( ;; )
   {
      status = rddTableCreate( rdd, path, schema );
      if( status == RDD_OK || ! rddRaise( status, rdd->name, 0, "DBCREATE", path, rddSysError(), T, ++tries ) )
         break;
   }
   free( schema );
   free( path );
}

void DbUseArea( xBool newArea, const char *driver, const char *name, const char *alias, int shared, xBool readOnly )
{
   const RddDriver *rdd = findDriver( driver );
   xBool       share = IIF( shared == NIL, ! isSet( _SET_EXCLUSIVE ), shared != 0 );
   char       *aliasName;
   char       *path;
   RddArea    *area;
   int         tries = 0;
   int         osCode;
   RddStatus   status = RDD_OK;

   netErr = F;
   if( newArea )
      selectedArea = freeAreaNumber();
   else
      DbCloseArea();
   if( ! atExit )
   {
      atexit( DbCloseAll );
      atExit = T;
   }
   if( rdd == NULL )
   {
      rddRaise( RDD_NO_DRIVER, defaultDriver->name, 0, "DBUSEAREA", NULL, 0, F, 0 );
      return;
   }
   if( selectedArea == 0 )
   {
      rddRaise( RDD_AREA_IN_USE, rdd->name, 0, "DBUSEAREA", NULL, 0, F, 0 );
      return;
   }
   aliasName = IIF( alias == NULL || *alias == 0, aliasFromFile( name ), copyText( alias ) );
   if( ! rddNameValid( aliasName, strlen( aliasName ) ) )
      status = RDD_BAD_ALIAS;
   else if( findAlias( aliasName ) != NULL )
      status = RDD_DUPLICATE_ALIAS;
   if( status != RDD_OK )
   {
      rddRaise( status, rdd->name, 0, aliasName, NULL, 0, F, 0 );
      free( aliasName );
      return;
   }
   rddNameCopy( aliasName, aliasName, strlen( aliasName ) );
   path = openPath( name, ".dbf" );
   for( ;; )
   {
      area = calloc( 1, sizeof( RddArea ) );
      area->number = selectedArea;
      area->driver = rdd;
      area->alias = copyText( aliasName );
      area->readOnly = readOnly;
      area->shared = share;
      status = rddTableOpen( area, path, share, readOnly );
      if( status == RDD_OK )
         status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
      if( status == RDD_OK )
      {
         insert( area );
         break;
      }
      osCode = IIF( status == RDD_LOCK_FAILED, RDD_SHARING_VIOLATION, IIF( status == RDD_OPEN_ERROR, rddSysError(), 0 ) );
      rddAreaClose( area );
      if( ! rddRaise( IIF( status == RDD_LOCK_FAILED, RDD_OPEN_ERROR, status ), rdd->name, 0, "DBUSEAREA", path, osCode, T, ++tries ) )
         break;
   }
   free( aliasName );
   free( path );
}

void DbCloseArea( void )
{
   RddArea *area = quietArea();

   if( area != NULL )
   {
      unrelate( area );
      unlinkArea( area );
      check( rddAreaClose( area ), NULL, "DBCLOSEAREA" );
   }
}

void DbCloseAll( void )
{
   RddStatus status = RDD_OK;
   RddStatus closed;
   RddArea  *area;

   while( areas != NULL )
   {
      area = areas;
      unrelate( area );
      areas = area->next;
      closed = rddAreaClose( area );
      status = IIF( status == RDD_OK, closed, status );
   }
   selectedArea = 1;
   check( status, NULL, "DBCLOSEALL" );
}

void DbCommit( void )
{
   RddArea *area = usedArea( "DBCOMMIT" );

   if( area != NULL )
      check( rddAreaCommit( area ), area, "DBCOMMIT" );
}

void DbCommitAll( void )
{
   RddArea *area;

   for( area = areas; area != NULL; area = area->next )
      check( rddAreaCommit( area ), area, "DBCOMMITALL" );
}

void DbSelectAreaC( const char *alias )
{
   int number = 0;
   int tries = 0;

   while( ! aliasNumber( alias, &number ) )
   {
      if( ! rddRaise( RDD_NO_ALIAS, defaultDriver->name, 0, alias, NULL, 0, T, ++tries ) )
         return;
   }
   selectNumber( number );
}

void DbSelectAreaN( int area )
{
   selectNumber( area );
}

int Select( const char *alias )
{
   int number = 0;

   if( alias == NULL || *alias == 0 )
      return selectedArea;
   aliasNumber( alias, &number );

   return number;
}

const char *Alias( int area )
{
   RddArea *item = findArea( IIF( area == NIL || area == 0, selectedArea, area ) );

   return IIF( item != NULL, item->alias, "" );
}

const char *Dbf( void )
{
   return Alias( NIL );
}

xBool Used( void )
{
   return quietArea() != NULL;
}

const DbField *DbStruct( void )
{
   RddArea *area = usedArea( "DBSTRUCT" );
   int      i;

   if( area == NULL )
      return NULL;
   if( area->structure == NULL )
   {
      area->structure = malloc( ( size_t )area->schema->count * sizeof( DbField ) );
      for( i = 0; i < area->schema->count; ++i )
      {
         area->structure[ i ].name = area->schema->fields[ i ].name;
         area->structure[ i ].type = area->schema->fields[ i ].type;
         area->structure[ i ].length = area->schema->fields[ i ].length;
         area->structure[ i ].decimals = area->schema->fields[ i ].decimals;
      }
   }

   return area->structure;
}

int AFields( const char **names, char *types, int *widths, int *decimals )
{
   RddArea *area = quietArea();
   int      i;

   if( area == NULL )
      return 0;
   for( i = 0; i < area->schema->count; ++i )
   {
      if( names != NULL )
         names[ i ] = area->schema->fields[ i ].name;
      if( types != NULL )
         types[ i ] = area->schema->fields[ i ].type;
      if( widths != NULL )
         widths[ i ] = area->schema->fields[ i ].length;
      if( decimals != NULL )
         decimals[ i ] = area->schema->fields[ i ].decimals;
   }

   return area->schema->count;
}

int FCount( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, area->schema->count, 0 );
}

int Header( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, rddTableHeaderLength( area ), 0 );
}

int RecSize( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, ( int )area->schema->recordLength, 0 );
}

int LUpdate( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, rddTableUpdated( area ), 0 );
}

/* ---------------------------------------------------------------------------------------------
   Records
   --------------------------------------------------------------------------------------------- */

void DbGoTop( void )
{
   RddArea *area = usedArea( "DBGOTOP" );

   if( area != NULL )
      check( rddAreaGoTop( area, isSet( _SET_DELETED ) ), area, "DBGOTOP" );
}

void DbGoBottom( void )
{
   RddArea *area = usedArea( "DBGOBOTTOM" );

   if( area != NULL )
      check( rddAreaGoBottom( area, isSet( _SET_DELETED ) ), area, "DBGOBOTTOM" );
}

void DbGoto( int record )
{
   RddArea *area = usedArea( "DBGOTO" );

   if( area != NULL )
      check( rddAreaGoTo( area, ( uint64_t )MAX( record, 0 ) ), area, "DBGOTO" );
}

void DbSkip( int records )
{
   RddArea *area = usedArea( "DBSKIP" );

   if( area != NULL )
      check( rddAreaSkip( area, IIF( records == NIL, 1, records ), isSet( _SET_DELETED ) ), area, "DBSKIP" );
}

xBool Bof( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, area->bof, T );
}

xBool Eof( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, area->eof, T );
}

xBool Found( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, area->found, F );
}

int RecNo( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, ( int )area->recNo, 0 );
}

int LastRec( void )
{
   RddArea *area = quietArea();
   uint64_t count = 0;

   if( area != NULL )
      check( rddAreaRecordCount( area, &count ), area, "LASTREC" );

   return ( int )count;
}

int RecCount( void )
{
   return LastRec();
}

void DbAppend( int releaseRecLocks )
{
   RddArea  *area = usedArea( "DBAPPEND" );
   RddStatus status;

   netErr = F;
   if( area == NULL )
      return;
   status = rddAreaAppend( area, IIF( releaseRecLocks == NIL, T, releaseRecLocks != 0 ) );
   check( IIF( status == RDD_LOCK_FAILED, RDD_APPEND_LOCK, status ), area, "DBAPPEND" );
}

void DbDelete( void )
{
   RddArea *area = usedArea( "DBDELETE" );

   if( area != NULL && ! area->eof )
      check( rddAreaDelete( area, T ), area, "DBDELETE" );
}

void DbRecall( void )
{
   RddArea *area = usedArea( "DBRECALL" );

   if( area != NULL && ! area->eof )
      check( rddAreaDelete( area, F ), area, "DBRECALL" );
}

xBool Deleted( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, area->deleted, F );
}

void DbSetFilter( DbFor condition, void *cargo, const char *expression )
{
   RddArea *area = usedArea( "DBSETFILTER" );

   if( area == NULL )
      return;
   area->filter = condition;
   area->filterData = cargo;
   free( area->filterText );
   area->filterText = copyText( IIF( expression != NULL, expression, "" ) );
}

void DbClearFilter( void )
{
   RddArea *area = usedArea( "DBCLEARFILTER" );

   if( area == NULL )
      return;
   area->filter = NULL;
   area->filterData = NULL;
   free( area->filterText );
   area->filterText = NULL;
}

const char *DbFilter( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL && area->filterText != NULL, area->filterText, "" );
}

void DbEval( DbAction block, const DbScopeOpts *scope )
{
   RddArea *area = usedArea( "DBEVAL" );
   RddEval  eval;

   if( area == NULL )
      return;
   eval.block = block;
   eval.cargo = IIF( scope != NULL, scope->cargo, NULL );
   check( scopeEval( area, scope, evalVisit, &eval ), area, "DBEVAL" );
}

/* ---------------------------------------------------------------------------------------------
   Fields
   --------------------------------------------------------------------------------------------- */

const char *FieldName( int position )
{
   RddField *item = fieldAt( quietArea(), position );

   return IIF( item != NULL, item->name, "" );
}

int FieldPos( const char *name )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, rddSchemaFind( area->schema, name ), 0 );
}

const char *FieldGetC( int field )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'C' );
   RddText   text = { NULL, 0 };
   RddStatus status = RDD_OK;

   if( item == NULL )
      return "";
   if( item->type == 'M' )
      status = rddMemoRead( rddTableMemo( area ), area->record + item->offset, &text );
   else
   {
      text.length = item->length;
      text.data = malloc( text.length + 1 );
      memcpy( text.data, area->record + item->offset, text.length );
      text.data[ text.length ] = 0;
   }
   if( status == RDD_OK && ! rddUtf8Valid( text.data, text.length ) )
      status = RDD_CORRUPT_FILE;
   if( status != RDD_OK )
   {
      free( text.data );
      rddRaise( status, area->driver->name, 0, item->name, NULL, 0, F, 0 );
      return "";
   }
   free( area->values[ field - 1 ] );
   area->values[ field - 1 ] = text.data;

   return text.data;
}

double FieldGetN( int field )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'N' );
   double    value = 0;

   if( item != NULL )
      rddNumberParse( area->record + item->offset, item->length, &value );

   return value;
}

int FieldGetD( int field )
{
   RddArea    *area = quietArea();
   RddField   *item = typedField( area, field, 'D' );
   const char *data;
   int         date = 0;
   int         i;

   if( item == NULL )
      return 0;
   data = area->record + item->offset;
   for( i = 0; i < 8 && data[ i ] >= '0' && data[ i ] <= '9'; ++i )
      date = date * 10 + data[ i ] - '0';

   return IIF( i == 8 && rddDateValid( date ), date, 0 );
}

xBool FieldGetL( int field )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'L' );
   char      value;

   if( item == NULL )
      return F;
   value = area->record[ item->offset ];

   return value == 'T' || value == 't' || value == 'Y' || value == 'y';
}

const char *FieldPutC( int field, const char *value )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'C' );
   size_t    length = strlen( value );
   size_t    stored;
   char      pointer[ 10 ];
   RddStatus status;

   if( item == NULL || area->eof )
      return value;
   status = rddCheckWrite( area );
   if( status == RDD_OK && ! rddUtf8Valid( value, length ) )
      status = RDD_INVALID_TEXT;
   if( status == RDD_OK && item->type == 'C' )
   {
      stored = rddTextFit( value, length, item->length );
      memcpy( area->record + item->offset, value, stored );
      memset( area->record + item->offset + stored, ' ', item->length - stored );
      area->dirty = T;
   }
   else if( status == RDD_OK )
   {
      memcpy( pointer, area->record + item->offset, 10 );
      status = rddMemoWrite( rddTableMemo( area ), value, length, pointer );
      if( status == RDD_OK )
      {
         memcpy( area->record + item->offset, pointer, 10 );
         area->dirty = T;
      }
   }
   check( status, area, item->name );

   return value;
}

double FieldPutN( int field, double value )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'N' );
   char      buffer[ 20 ];
   RddStatus status;

   if( item == NULL || area->eof )
      return value;
   status = rddNumberFormat( value, item->length, item->decimals, buffer );
   if( status == RDD_FIELD_OVERFLOW )
      memset( buffer, '*', item->length );
   if( status == RDD_OK || status == RDD_FIELD_OVERFLOW )
   {
      RddStatus stored = store( area, item, buffer );

      status = IIF( stored == RDD_OK, status, stored );
   }
   check( status, area, item->name );

   return value;
}

int FieldPutD( int field, int value )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'D' );
   char      buffer[ 9 ] = "        ";
   RddStatus status = RDD_OK;

   if( item == NULL || area->eof )
      return value;
   if( value != 0 && ! rddDateValid( value ) )
      status = RDD_INVALID_FIELD_VALUE;
   else if( value != 0 )
      snprintf( buffer, sizeof( buffer ), "%08d", value );
   if( status == RDD_OK )
      status = store( area, item, buffer );
   check( status, area, item->name );

   return value;
}

xBool FieldPutL( int field, xBool value )
{
   RddArea  *area = quietArea();
   RddField *item = typedField( area, field, 'L' );

   if( item == NULL || area->eof )
      return value;
   check( store( area, item, IIF( value, "T", "F" ) ), area, item->name );

   return value;
}

xBool DbFileGet( int field, const char *targetFile, int mode )
{
   RddArea  *area = quietArea();
   RddField *item = fieldAt( area, field );
   RddText   text = { NULL, 0 };
   RddFile  *file = NULL;
   int64_t   offset = 0;
   RddStatus status;

   if( item == NULL )
      return F;
   if( item->type != 'M' && item->type != 'P' )
      return check( RDD_FIELD_TYPE, area, "DBFILEGET" );
   status = rddMemoRead( rddTableMemo( area ), area->record + item->offset, &text );
   if( status == RDD_OK && mode == FILEGET_APPEND )
      file = rddSysFileOpen( targetFile, F, F );
   if( file != NULL )
      offset = rddSysFileSize( file );
   if( status == RDD_OK && file == NULL )
      file = rddSysFileCreate( targetFile );
   if( status == RDD_OK && file == NULL )
      status = RDD_CREATE_ERROR;
   if( status == RDD_OK && ( offset < 0 || ! rddSysFileWriteAt( file, text.data, text.length, offset ) ) )
      status = RDD_WRITE_ERROR;
   if( file != NULL && ! rddSysFileClose( file ) && status == RDD_OK )
      status = RDD_CLOSE_ERROR;
   free( text.data );
   if( status != RDD_OK )
      rddRaise( status, area->driver->name, 0, "DBFILEGET", targetFile, rddSysError(), F, 0 );

   return status == RDD_OK;
}

xBool DbFilePut( int field, const char *sourceFile )
{
   RddArea  *area = quietArea();
   RddField *item = fieldAt( area, field );
   RddFile  *file;
   char      pointer[ 10 ];
   char     *data = NULL;
   int64_t   size = 0;
   RddStatus status;

   if( item == NULL || area->eof )
      return F;
   if( item->type != 'M' && item->type != 'P' )
      return check( RDD_FIELD_TYPE, area, "DBFILEPUT" );
   status = rddCheckWrite( area );
   if( status != RDD_OK )
      return check( status, area, "DBFILEPUT" );
   file = rddSysFileOpen( sourceFile, T, T );
   if( file == NULL )
   {
      rddRaise( RDD_OPEN_ERROR, area->driver->name, 0, "DBFILEPUT", sourceFile, rddSysError(), F, 0 );
      return F;
   }
   size = rddSysFileSize( file );
   if( size < 0 )
      status = RDD_READ_ERROR;
   if( status == RDD_OK )
      data = malloc( ( size_t )size + 1 );
   if( status == RDD_OK && size > 0 && ! rddSysFileReadAt( file, data, ( size_t )size, 0 ) )
      status = RDD_READ_ERROR;
   rddSysFileClose( file );
   memcpy( pointer, area->record + item->offset, 10 );
   if( status == RDD_OK )
      status = rddMemoWrite( rddTableMemo( area ), data, ( size_t )size, pointer );
   if( status == RDD_OK )
   {
      memcpy( area->record + item->offset, pointer, 10 );
      area->dirty = T;
   }
   free( data );

   return check( status, area, "DBFILEPUT" );
}

/* ---------------------------------------------------------------------------------------------
   Locks
   --------------------------------------------------------------------------------------------- */

static xBool lockResult( RddStatus status, RddArea *area, const char *operation )
{
   if( status == RDD_LOCK_FAILED )
      return F;

   return check( status, area, operation );
}

xBool RLock( void )
{
   RddArea  *area = usedArea( "RLOCK" );
   RddStatus status;

   if( area == NULL )
      return F;
   if( area->eof )
      return T;
   status = rddAreaUnlock( area, 0 );
   if( status == RDD_OK )
      status = rddAreaLock( area, area->recNo );

   return lockResult( status, area, "RLOCK" );
}

xBool FLock( void )
{
   RddArea  *area = usedArea( "FLOCK" );
   RddStatus status;

   if( area == NULL )
      return F;
   status = rddAreaUnlock( area, 0 );
   if( status == RDD_OK )
      status = rddAreaLock( area, 0 );

   return lockResult( status, area, "FLOCK" );
}

xBool DbRLock( int record )
{
   RddArea *area = usedArea( "DBRLOCK" );

   if( area == NULL )
      return F;
   if( record == NIL )
      return RLock();

   return lockResult( rddAreaLock( area, ( uint64_t )MAX( record, 0 ) ), area, "DBRLOCK" );
}

void DbRUnlock( int record )
{
   RddArea *area = usedArea( "DBRUNLOCK" );

   if( area != NULL )
      check( rddAreaUnlock( area, ( uint64_t )IIF( record == NIL, 0, MAX( record, 0 ) ) ), area, "DBRUNLOCK" );
}

const int *DbRLockList( void )
{
   RddArea        *area = quietArea();
   const uint64_t *locks = NULL;
   int             count = 0;
   int             i;

   if( area != NULL )
      locks = rddTableLocks( area, &count );
   free( lockList );
   lockList = malloc( ( size_t )( count + 1 ) * sizeof( int ) );
   for( i = 0; i < count; ++i )
      lockList[ i ] = ( int )locks[ i ];
   lockList[ count ] = 0;

   return lockList;
}

void DbUnlock( void )
{
   RddArea *area = quietArea();

   if( area != NULL )
      check( rddAreaUnlock( area, 0 ), area, "DBUNLOCK" );
}

void DbUnlockAll( void )
{
   RddArea *area;

   for( area = areas; area != NULL; area = area->next )
      check( rddAreaUnlock( area, 0 ), area, "DBUNLOCKALL" );
}

/* ---------------------------------------------------------------------------------------------
   Relations
   --------------------------------------------------------------------------------------------- */

void DbSetRelationC( const char *alias, const DbKey *key, const char *expression )
{
   RddArea *area = usedArea( "DBSETRELATION" );
   int      number = 0;
   RddArea *child;

   if( area == NULL )
      return;
   aliasNumber( alias, &number );
   child = findArea( number );
   if( child == NULL )
      rddRaise( RDD_NO_ALIAS, area->driver->name, 0, alias, NULL, 0, F, 0 );
   else
      setRelation( area, child, key, expression );
}

void DbSetRelationN( int area, const DbKey *key, const char *expression )
{
   RddArea *parent = usedArea( "DBSETRELATION" );
   RddArea *child;

   if( parent == NULL )
      return;
   child = findArea( area );
   if( child == NULL )
      rddRaise( RDD_AREA_NOT_FOUND, parent->driver->name, 0, "DBSETRELATION", NULL, 0, F, 0 );
   else
      setRelation( parent, child, key, expression );
}

void DbClearRelation( void )
{
   RddArea *area = quietArea();

   if( area != NULL )
      relationsFree( area );
}

const char *DbRelation( int relation )
{
   RddRelation *item = relationAt( relation );

   return IIF( item != NULL, item->expression, "" );
}

int DbRSelect( int relation )
{
   RddRelation *item = relationAt( relation );

   return IIF( item != NULL, item->child->number, 0 );
}

/* ---------------------------------------------------------------------------------------------
   Indexes
   --------------------------------------------------------------------------------------------- */

static xBool sameBag( const char *bag, const RddIndex *index )
{
   const char *base;
   size_t      length;
   const char *name = rddOrderBag( index );
   size_t      i;

   if( bag == NULL || *bag == 0 )
      return T;
   base = baseName( bag );
   length = strcspn( base, "." );
   if( strlen( name ) != length )
      return F;
   for( i = 0; i < length; ++i )
   {
      char left = ( char )IIF( base[ i ] >= 'a' && base[ i ] <= 'z', base[ i ] - 'a' + 'A', base[ i ] );
      char right = ( char )IIF( name[ i ] >= 'a' && name[ i ] <= 'z', name[ i ] - 'a' + 'A', name[ i ] );

      if( left != right )
         return F;
   }

   return T;
}

static RddIndex *orderByNumber( RddArea *area, int order )
{
   if( area == NULL )
      return NULL;

   return rddOrderAt( area, IIF( order == NIL, 0, order ) );
}

static RddIndex *orderByName( RddArea *area, const char *name, const char *bag )
{
   RddIndex *index;
   int       position;

   if( area == NULL )
      return NULL;
   if( name == NULL || *name == 0 )
      return area->order;
   for( position = 1; position <= rddOrderCount( area ); ++position )
   {
      index = rddOrderAt( area, position );
      if( rddNameEqual( rddOrderName( index ), name ) && sameBag( bag, index ) )
         return index;
   }

   return NULL;
}

static xBool seek( const RddValue *value, int softSeek, xBool last )
{
   RddArea *area = usedArea( "DBSEEK" );
   xBool    soft = IIF( softSeek == NIL, isSet( _SET_SOFTSEEK ), softSeek != 0 );

   if( area == NULL )
      return F;
   if( area->order == NULL )
   {
      rddRaise( RDD_NO_ORDER, area->driver->name, 0, "DBSEEK", NULL, 0, F, 0 );
      return F;
   }
   check( rddOrderSeek( area, value, soft, last, isSet( _SET_DELETED ) ), area, "DBSEEK" );

   return area->found;
}

static RddStatus keyCount( RddArea *area, RddIndex *index, uint64_t *count )
{
   *count = 0;
   if( area == NULL )
      return RDD_OK;
   if( index == NULL && area->order == NULL )
      return rddAreaRecordCount( area, count );
   if( index == NULL )
      return RDD_OK;

   return rddOrderKeyCount( area, index, count );
}

static RddStatus keyNo( RddArea *area, RddIndex *index, uint64_t *number )
{
   *number = 0;
   if( area == NULL )
      return RDD_OK;
   if( index == NULL && area->order == NULL )
   {
      *number = IIF( area->eof, 0, area->recNo );
      return RDD_OK;
   }
   if( index == NULL )
      return RDD_OK;

   return rddOrderKeyNo( area, index, number );
}

static xBool keyValue( RddValue *value, char type )
{
   RddArea *area = quietArea();

   memset( value, 0, sizeof( RddValue ) );
   value->c = "";
   if( area == NULL )
      return F;
   rddOrderKeyValue( area, value, keyText );
   if( value->type != 0 && value->type != type )
   {
      rddRaise( RDD_FIELD_TYPE, area->driver->name, 0, "ORDKEYVAL", NULL, 0, F, 0 );
      return F;
   }

   return value->type != 0;
}

static RddValue *scopeValue( RddValue *value, char type, xBool clear )
{
   value->type = type;

   return IIF( clear, NULL, value );
}

static xBool scopeSet( int which, RddValue *value, RddValue *previous )
{
   RddArea *area = usedArea( "ORDSCOPE" );

   memset( previous, 0, sizeof( RddValue ) );
   previous->c = "";
   if( area == NULL || area->order == NULL )
      return F;

   return check( rddOrderScope( area, which, value, previous, scopeText ), area, "ORDSCOPE" ) && previous->type != 0;
}

static void createOrder( const char *bag, const char *orderName, const char *expKey, const DbKey *key, int unique, const char *operation )
{
   RddArea    *area = usedArea( operation );
   const char *file = IIF( bag != NULL && *bag != 0, bag, orderName );
   char       *path;
   int         tries = 0;
   RddStatus   status;

   if( area == NULL )
      return;
   if( file == NULL || *file == 0 )
   {
      rddRaise( RDD_INVALID_ARGUMENT, area->driver->name, 1006, operation, NULL, 0, F, 0 );
      area->condition.set = F;
      return;
   }
   path = createPath( file, ".ntx" );
   for( ;; )
   {
      status = rddOrderCreate( area, path, orderName, IIF( expKey != NULL, expKey, "" ), key, IIF( unique == NIL, isSet( _SET_UNIQUE ), unique != 0 ), &area->condition );
      if( status == RDD_OK )
         status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
      if( status == RDD_OK || status != RDD_CREATE_ERROR )
         break;
      if( ! rddRaise( status, area->driver->name, 1006, operation, path, rddSysError(), T, ++tries ) )
         break;
   }
   area->condition.set = F;
   check( IIF( status == RDD_CREATE_ERROR, RDD_OK, status ), area, operation );
   free( path );
}

xBool OrdCondSet( const OrdCondOpts *opts )
{
   RddArea *area = usedArea( "ORDCONDSET" );
   size_t   length;

   if( area == NULL )
      return F;
   memset( &area->condition, 0, sizeof( area->condition ) );
   if( opts == NULL )
      return T;
   area->condition.opts = *opts;
   area->condition.opts.forExpression = NULL;
   if( opts->forExpression != NULL )
   {
      length = MIN( strlen( opts->forExpression ), ( size_t )RDD_MAX_EXPRESSION );
      memcpy( area->condition.forExpression, opts->forExpression, length );
      area->condition.opts.forExpression = area->condition.forExpression;
   }
   area->condition.set = T;

   return T;
}

void OrdCreate( const char *orderBagName, const char *orderName, const char *expKey, const DbKey *key, int unique )
{
   createOrder( orderBagName, orderName, expKey, key, unique, "ORDCREATE" );
}

void DbCreateIndex( const char *indexName, const char *keyExpr, const DbKey *key, int unique )
{
   createOrder( indexName, NULL, keyExpr, key, unique, "DBCREATEINDEX" );
}

void OrdListAdd( const char *orderBagName, const char *orderName, const DbKey *key )
{
   RddArea  *area = usedArea( "ORDLISTADD" );
   char     *path;
   xBool     first;
   int       tries = 0;
   RddStatus status;

   UNUSED( orderName );
   if( area == NULL )
      return;
   path = openPath( orderBagName, ".ntx" );
   first = area->order == NULL;
   status = rddAreaFlush( area );
   while( status == RDD_OK )
   {
      status = rddOrderOpen( area, path, key );
      if( status != RDD_OPEN_ERROR )
         break;
      if( ! rddRaise( status, area->driver->name, 1003, "ORDLISTADD", path, rddSysError(), T, ++tries ) )
      {
         status = RDD_OK;
         first = F;
         break;
      }
      status = RDD_OK;
   }
   if( status == RDD_OK && first && area->order != NULL )
      status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
   check( status, area, "ORDLISTADD" );
   free( path );
}

void DbSetIndex( const char *orderBagName, const DbKey *key )
{
   OrdListAdd( orderBagName, NULL, key );
}

void OrdListClear( void )
{
   RddArea *area = usedArea( "ORDLISTCLEAR" );

   if( area != NULL && check( rddAreaFlush( area ), area, "ORDLISTCLEAR" ) )
      rddOrderCloseAll( area );
}

void DbClearIndex( void )
{
   OrdListClear();
}

void OrdListRebuild( void )
{
   RddArea  *area = usedArea( "ORDLISTREBUILD" );
   RddStatus status;

   if( area == NULL )
      return;
   status = rddOrderRebuild( area, &area->condition );
   area->condition.set = F;
   if( status == RDD_OK )
      status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
   check( status, area, "ORDLISTREBUILD" );
}

void DbReindex( void )
{
   OrdListRebuild();
}

void DbSetOrder( int order )
{
   RddArea  *area = usedArea( "DBSETORDER" );
   RddIndex *index;

   if( area == NULL )
      return;
   if( order == 0 )
   {
      area->order = NULL;
      return;
   }
   index = rddOrderAt( area, order );
   if( index != NULL )
      area->order = index;
}

int IndexOrd( void )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, rddOrderPosition( area, area->order ), 0 );
}

const char *IndexKey( int order )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL, rddOrderExpression( index ), "" );
}

const char *IndexExt( void )
{
   return ".ntx";
}

const char *OrdSetFocusC( const char *orderName, const char *orderBagName )
{
   RddArea    *area = usedArea( "ORDSETFOCUS" );
   RddIndex   *index;
   const char *previous;

   if( area == NULL )
      return "";
   previous = IIF( area->order != NULL, rddOrderName( area->order ), "" );
   if( orderName != NULL && *orderName != 0 )
   {
      index = orderByName( area, orderName, orderBagName );
      if( index != NULL )
         area->order = index;
   }

   return previous;
}

const char *OrdSetFocusN( int order, const char *orderBagName )
{
   RddArea    *area = usedArea( "ORDSETFOCUS" );
   RddIndex   *index;
   const char *previous;

   UNUSED( orderBagName );
   if( area == NULL )
      return "";
   previous = IIF( area->order != NULL, rddOrderName( area->order ), "" );
   if( order == 0 )
      area->order = NULL;
   else if( order != NIL )
   {
      index = rddOrderAt( area, order );
      if( index != NULL )
         area->order = index;
   }

   return previous;
}

const char *OrdName( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL && sameBag( orderBagName, index ), rddOrderName( index ), "" );
}

int OrdNumber( const char *orderName, const char *orderBagName )
{
   RddArea *area = quietArea();

   return IIF( area != NULL, rddOrderPosition( area, orderByName( area, orderName, orderBagName ) ), 0 );
}

const char *OrdBagExt( void )
{
   return ".ntx";
}

const char *OrdBagNameC( const char *orderName )
{
   RddIndex *index = orderByName( quietArea(), orderName, NULL );

   return IIF( index != NULL, rddOrderBag( index ), "" );
}

const char *OrdBagNameN( int order )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL, rddOrderBag( index ), "" );
}

const char *OrdKeyC( const char *orderName, const char *orderBagName )
{
   RddIndex *index = orderByName( quietArea(), orderName, orderBagName );

   return IIF( index != NULL, rddOrderExpression( index ), "" );
}

const char *OrdKeyN( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL && sameBag( orderBagName, index ), rddOrderExpression( index ), "" );
}

const char *OrdForC( const char *orderName, const char *orderBagName )
{
   RddIndex *index = orderByName( quietArea(), orderName, orderBagName );

   return IIF( index != NULL, rddOrderFor( index ), "" );
}

const char *OrdForN( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL && sameBag( orderBagName, index ), rddOrderFor( index ), "" );
}

xBool OrdDescendC( const char *orderName, const char *orderBagName, int newDescend )
{
   RddIndex *index = orderByName( quietArea(), orderName, orderBagName );

   return IIF( index != NULL, rddOrderDescend( index, newDescend ), F );
}

xBool OrdDescendN( int order, const char *orderBagName, int newDescend )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return IIF( index != NULL && sameBag( orderBagName, index ), rddOrderDescend( index, newDescend ), F );
}

xBool OrdIsUniqueC( const char *orderName, const char *orderBagName )
{
   RddIndex *index = orderByName( quietArea(), orderName, orderBagName );

   return index != NULL && rddOrderUnique( index );
}

xBool OrdIsUniqueN( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return index != NULL && sameBag( orderBagName, index ) && rddOrderUnique( index );
}

int OrdKeyCountC( const char *orderName, const char *orderBagName )
{
   RddArea *area = quietArea();
   uint64_t count = 0;

   check( keyCount( area, orderByName( area, orderName, orderBagName ), &count ), area, "ORDKEYCOUNT" );

   return ( int )count;
}

int OrdKeyCountN( int order, const char *orderBagName )
{
   RddArea *area = quietArea();
   uint64_t count = 0;

   UNUSED( orderBagName );
   check( keyCount( area, orderByNumber( area, order ), &count ), area, "ORDKEYCOUNT" );

   return ( int )count;
}

int OrdKeyNoC( const char *orderName, const char *orderBagName )
{
   RddArea *area = quietArea();
   uint64_t number = 0;

   check( keyNo( area, orderByName( area, orderName, orderBagName ), &number ), area, "ORDKEYNO" );

   return ( int )number;
}

int OrdKeyNoN( int order, const char *orderBagName )
{
   RddArea *area = quietArea();
   uint64_t number = 0;

   UNUSED( orderBagName );
   check( keyNo( area, orderByNumber( area, order ), &number ), area, "ORDKEYNO" );

   return ( int )number;
}

// The key of the current record into (adding) or out of a custom order
static xBool keyChange( RddIndex *index, xBool adding, const char *operation )
{
   RddArea *area = usedArea( operation );
   xBool    done = F;

   if( area == NULL || index == NULL )
      return F;

   return check( rddOrderKeyChange( area, index, adding, &done ), area, operation ) && done;
}

xBool OrdKeyAddC( const char *orderName, const char *orderBagName )
{
   return keyChange( orderByName( quietArea(), orderName, orderBagName ), T, "ORDKEYADD" );
}

xBool OrdKeyAddN( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return keyChange( IIF( index != NULL && sameBag( orderBagName, index ), index, NULL ), T, "ORDKEYADD" );
}

xBool OrdKeyDelC( const char *orderName, const char *orderBagName )
{
   return keyChange( orderByName( quietArea(), orderName, orderBagName ), F, "ORDKEYDEL" );
}

xBool OrdKeyDelN( int order, const char *orderBagName )
{
   RddIndex *index = orderByNumber( quietArea(), order );

   return keyChange( IIF( index != NULL && sameBag( orderBagName, index ), index, NULL ), F, "ORDKEYDEL" );
}

xBool OrdKeyGoto( int keyNo )
{
   RddArea  *area = usedArea( "ORDKEYGOTO" );
   RddStatus status;

   if( area == NULL || keyNo < 1 )
      return F;
   if( area->order == NULL )
      status = rddAreaGoTo( area, ( uint64_t )keyNo );
   else
   {
      status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
      if( status == RDD_OK && keyNo > 1 )
         status = rddAreaSkip( area, keyNo - 1, isSet( _SET_DELETED ) );
   }

   return check( status, area, "ORDKEYGOTO" ) && ! area->eof;
}

xBool OrdSkipUnique( int direction )
{
   RddArea  *area = usedArea( "ORDSKIPUNIQUE" );
   xBool     backwards = direction != NIL && direction < 0;
   RddStatus status;

   if( area == NULL )
      return F;
   if( area->order == NULL )
      status = rddAreaSkip( area, IIF( backwards, -1, 1 ), isSet( _SET_DELETED ) );
   else
      status = rddOrderSkipUnique( area, backwards, isSet( _SET_DELETED ) );

   return check( status, area, "ORDSKIPUNIQUE" );
}

const char *OrdKeyValC( void )
{
   RddValue value;

   return IIF( keyValue( &value, 'C' ), keyText, "" );
}

double OrdKeyValN( void )
{
   RddValue value;

   return IIF( keyValue( &value, 'N' ), value.n, 0 );
}

int OrdKeyValD( void )
{
   RddValue value;

   return IIF( keyValue( &value, 'D' ), value.d, 0 );
}

xBool OrdKeyValL( void )
{
   RddValue value;

   return keyValue( &value, 'L' ) && value.l;
}

const char *OrdScopeC( int scope, const char *value )
{
   RddValue item;
   RddValue previous;

   memset( &item, 0, sizeof( item ) );
   item.c = value;

   return IIF( scopeSet( scope, scopeValue( &item, 'C', value == NULL ), &previous ), scopeText, "" );
}

double OrdScopeN( int scope, double value )
{
   RddValue item;
   RddValue previous;

   memset( &item, 0, sizeof( item ) );
   item.n = value;

   return IIF( scopeSet( scope, scopeValue( &item, 'N', value == NIL ), &previous ), previous.n, NIL );
}

int OrdScopeD( int scope, int value )
{
   RddValue item;
   RddValue previous;

   memset( &item, 0, sizeof( item ) );
   item.d = value;

   return IIF( scopeSet( scope, scopeValue( &item, 'D', value == NIL ), &previous ), previous.d, NIL );
}

int OrdScopeL( int scope, int value )
{
   RddValue item;
   RddValue previous;

   memset( &item, 0, sizeof( item ) );
   item.l = value != 0;

   return IIF( scopeSet( scope, scopeValue( &item, 'L', value == NIL ), &previous ), ( int )previous.l, NIL );
}

xBool DbSeekC( const char *key, int softSeek, xBool last )
{
   RddValue value;

   memset( &value, 0, sizeof( value ) );
   value.type = 'C';
   value.c = key;

   return seek( &value, softSeek, last );
}

xBool DbSeekN( double key, int softSeek, xBool last )
{
   RddValue value;

   memset( &value, 0, sizeof( value ) );
   value.type = 'N';
   value.n = key;

   return seek( &value, softSeek, last );
}

xBool DbSeekD( int key, int softSeek, xBool last )
{
   RddValue value;

   memset( &value, 0, sizeof( value ) );
   value.type = 'D';
   value.d = key;

   return seek( &value, softSeek, last );
}

xBool DbSeekL( xBool key, int softSeek, xBool last )
{
   RddValue value;

   memset( &value, 0, sizeof( value ) );
   value.type = 'L';
   value.l = key;

   return seek( &value, softSeek, last );
}

/* ---------------------------------------------------------------------------------------------
   Commands
   --------------------------------------------------------------------------------------------- */

void DbPack( void )
{
   RddArea  *area = usedArea( "__DBPACK" );
   RddStatus status;

   if( area == NULL )
      return;
   status = rddAreaPack( area, F );
   if( status == RDD_OK )
      status = rddAreaGoTop( area, isSet( _SET_DELETED ) );
   check( status, area, "__DBPACK" );
}

void DbZap( void )
{
   RddArea *area = usedArea( "__DBZAP" );

   if( area != NULL )
      check( rddAreaPack( area, T ), area, "__DBZAP" );
}

void DbLocate( const DbScopeOpts *scope )
{
   RddArea    *area = usedArea( "__DBLOCATE" );
   DbScopeOpts all;
   int         remaining;
   xBool       deleted = isSet( _SET_DELETED );
   RddStatus   status = RDD_OK;

   if( area == NULL )
      return;
   if( scope == NULL )
   {
      memset( &all, 0, sizeof( all ) );
      scope = &all;
   }
   area->locate = scope->forCondition;
   area->locateData = scope->cargo;
   remaining = scope->next;
   if( scope->record > 0 )
      status = rddAreaGoTo( area, ( uint64_t )scope->record );
   else if( scope->next < 0 )
      return;
   else if( scope->next == 0 && scope->whileCondition == NULL && ! scope->rest )
      status = rddAreaGoTop( area, deleted );
   area->found = F;
   while( status == RDD_OK && ! area->eof )
   {
      if( scope->whileCondition != NULL && ! rddConditionEval( area, scope->whileCondition, scope->cargo ) )
         break;
      if( scope->forCondition == NULL || rddConditionEval( area, scope->forCondition, scope->cargo ) )
      {
         area->found = T;
         break;
      }
      if( scope->record > 0 || ( scope->next > 0 && --remaining < 1 ) )
         break;
      status = rddAreaSkip( area, 1, deleted );
   }
   check( status, area, "__DBLOCATE" );
}

void DbContinue( void )
{
   RddArea  *area = usedArea( "__DBCONTINUE" );
   xBool     deleted = isSet( _SET_DELETED );
   RddStatus status;

   if( area == NULL || area->locate == NULL )
      return;
   status = rddAreaSkip( area, 1, deleted );
   area->found = F;
   while( status == RDD_OK && ! area->eof )
   {
      if( rddConditionEval( area, area->locate, area->locateData ) )
      {
         area->found = T;
         break;
      }
      status = rddAreaSkip( area, 1, deleted );
   }
   check( status, area, "__DBCONTINUE" );
}

void DbCopy( const char *file, const char **fields, int count, const DbScopeOpts *scope, const char *driver )
{
   RddArea    *area = usedArea( "__DBCOPY" );
   const RddDriver *rdd = findDriver( driver );
   RddSchema  *schema = NULL;
   RddArea    *target = NULL;
   char       *path;
   RddStatus   status;
   RddStatus   closed;

   if( area == NULL )
      return;
   if( rdd == NULL )
   {
      rddRaise( RDD_NO_DRIVER, area->driver->name, 0, "__DBCOPY", NULL, 0, F, 0 );
      return;
   }
   path = createPath( file, ".dbf" );
   status = rddAreaFlush( area );
   if( status == RDD_OK )
      status = copySchema( rdd, area, fields, count, &schema );
   if( status == RDD_OK )
      status = rddTableCreate( rdd, path, schema );
   if( status == RDD_OK )
      status = temporary( path, rdd, F, &target );
   if( status == RDD_OK )
      status = scopeEval( area, scope, copyVisit, target );
   if( target != NULL )
   {
      closed = rddAreaClose( target );
      status = IIF( status == RDD_OK, closed, status );
   }
   if( status != RDD_OK )
      rddRaise( status, rdd->name, 0, "__DBCOPY", path, IIF( status == RDD_CREATE_ERROR || status == RDD_OPEN_ERROR, rddSysError(), 0 ), F, 0 );
   free( schema );
   free( path );
}

void DbApp( const char *file, const char **fields, int count, const DbScopeOpts *scope, const char *driver )
{
   RddArea    *area = usedArea( "__DBAPP" );
   const RddDriver *rdd = findDriver( driver );
   RddArea    *source = NULL;
   RddCopy     copy;
   char       *path;
   RddStatus   status;
   RddStatus   closed;

   if( area == NULL )
      return;
   if( rdd == NULL )
   {
      rddRaise( RDD_NO_DRIVER, area->driver->name, 0, "__DBAPP", NULL, 0, F, 0 );
      return;
   }
   path = openPath( file, ".dbf" );
   copy.target = area;
   copy.fields = fields;
   copy.count = count;
   status = temporary( path, rdd, T, &source );
   if( status == RDD_OK )
      status = scopeEval( source, scope, appendVisit, &copy );
   if( status == RDD_OK )
      status = rddAreaFlush( area );
   if( status == RDD_OK && area->shared && ! area->eof )
      status = rddAreaUnlock( area, area->recNo );
   if( source != NULL )
   {
      closed = rddAreaClose( source );
      status = IIF( status == RDD_OK, closed, status );
   }
   if( status != RDD_OK )
      rddRaise( IIF( status == RDD_LOCK_FAILED, RDD_APPEND_LOCK, status ), rdd->name, 0, "__DBAPP", path, IIF( status == RDD_OPEN_ERROR, rddSysError(), 0 ), F, 0 );
   free( path );
}