/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-core.c
 *
 */

#include "xdev-rdd-internal.h"

const RddDriver rddDriverDbfNtx = { "DBFNTX", T, 10, INT64_C( 1000000000 ), INT64_C( 1000000000 ), INT64_C( 1000000000 ), 1 };
const RddDriver rddDriverXdev = { "XDEV", F, RDD_MAX_NAME, INT64_C( 0x7F00000000000000 ), INT64_C( 0xFFFFFFFE ), INT64_C( 0x7FFFFFFF00000001 ), INT64_C( 0x10001 ) };

/* ---------------------------------------------------------------------------------------------
   UTF-8 text
   --------------------------------------------------------------------------------------------- */

xBool rddUtf8Valid( const char *text, size_t length )
{
   const unsigned char *data = ( const unsigned char * )text;
   size_t               i = 0;
   size_t               count;
   size_t               j;

   while( i < length )
   {
      unsigned char first = data[ i ];
      unsigned char low = 0x80;
      unsigned char high = 0xBF;

      if( first < 0x80 )
         count = 0;
      else if( first >= 0xC2 && first <= 0xDF )
         count = 1;
      else if( first >= 0xE0 && first <= 0xEF )
         count = 2;
      else if( first >= 0xF0 && first <= 0xF4 )
         count = 3;
      else
         return F;
      if( first == 0xE0 )
         low = 0xA0;
      else if( first == 0xED )
         high = 0x9F;
      else if( first == 0xF0 )
         low = 0x90;
      else if( first == 0xF4 )
         high = 0x8F;
      if( i + count >= length )
         return F;
      for( j = 1; j <= count; ++j )
      {
         if( data[ i + j ] < IIF( j == 1, low, 0x80 ) || data[ i + j ] > IIF( j == 1, high, 0xBF ) )
            return F;
      }
      i += count + 1;
   }

   return T;
}

size_t rddTextFit( const char *text, size_t length, size_t limit )
{
   if( length <= limit )
      return length;
   while( limit > 0 && ( ( unsigned char )text[ limit ] & 0xC0 ) == 0x80 )
      --limit;

   return limit;
}

/* ---------------------------------------------------------------------------------------------
   Numbers and dates
   --------------------------------------------------------------------------------------------- */

RddStatus rddNumberParse( const char *data, size_t length, double *value )
{
   size_t      begin = 0;
   size_t      end = length;
   size_t      position;
   long double number = 0;
   long double scale = 1;
   xBool       negative = F;
   xBool       point = F;
   int         digits = 0;

   *value = 0;
   while( begin < end && data[ begin ] == ' ' )
      ++begin;

   while( end > begin && data[ end - 1 ] == ' ' )
      --end;

   position = begin;
   while( position < end && data[ position ] == '*' )
      ++position;

   if( position == end )
      return RDD_OK;

   position = begin;
   if( data[ position ] == '-' || data[ position ] == '+' )
      negative = data[ position++ ] == '-';

   for( ; position < end; ++position )
   {
      if( data[ position ] == '.' && ! point )
         point = T;
      else if( data[ position ] >= '0' && data[ position ] <= '9' )
      {
         ++digits;
         number = number * 10 + ( data[ position ] - '0' );
         if( point )
            scale *= 10;
      }
      else
         return RDD_INVALID_FIELD_VALUE;
   }

   if( digits == 0 )
      return RDD_INVALID_FIELD_VALUE;

   *value = ( double )( IIF( negative, -number, number ) / scale );

   return RDD_OK;
}

RddStatus rddNumberFormat( double value, size_t width, size_t decimals, char *output )
{
   char        scientific[ 32 ];
   char        digits[ 16 ];
   char        units[ 22 ];
   const char *exponent;
   size_t      count = 0;
   size_t      begin = 0;
   size_t      length;
   size_t      position;
   size_t      padding;
   size_t      i;
   int         kept;
   xBool       negative = value < 0;
   xBool       carry;

   if( ! isfinite( value ) )
      return RDD_FIELD_OVERFLOW;
   snprintf( scientific, sizeof( scientific ), "%.15e", IIF( negative, -value, value ) );
   exponent = strchr( scientific, 'e' );
   for( i = 0; scientific + i < exponent; ++i )
   {
      if( scientific[ i ] >= '0' && scientific[ i ] <= '9' )
         digits[ count++ ] = scientific[ i ];
   }
   kept = atoi( exponent + 1 ) + 1 + ( int )decimals;
   if( kept > ( int )width )
      return RDD_FIELD_OVERFLOW;
   count = IIF( kept > 0, ( size_t )kept, 1 );
   units[ 0 ] = '0';
   for( i = 0; i < count; ++i )
      units[ i + 1 ] = IIF( kept > 0 && i < sizeof( digits ), digits[ i ], '0' );
   carry = kept >= 0 && kept < ( int )sizeof( digits ) && digits[ kept ] >= '5';
   for( i = count; carry; --i )
   {
      carry = units[ i ] == '9';
      units[ i ] = ( char )IIF( carry, '0', units[ i ] + 1 );
   }
   ++count;
   while( begin + 1 < count && units[ begin ] == '0' )
      ++begin;
   count -= begin;
   if( count == 1 && units[ begin ] == '0' )
      negative = F;
   padding = IIF( count <= decimals, decimals + 1 - count, 0 );
   length = count + padding + negative + ( decimals != 0 );
   if( length > width )
      return RDD_FIELD_OVERFLOW;
   position = width - length;
   memset( output, ' ', position );
   if( negative )
      output[ position++ ] = '-';
   for( i = 0; i < count + padding; ++i )
   {
      if( decimals != 0 && i == count + padding - decimals )
         output[ position++ ] = '.';
      output[ position++ ] = IIF( i < padding, '0', units[ begin + i - padding ] );
   }

   return RDD_OK;
}

xBool rddDateValid( int date )
{
   static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
   int              year = date / 10000;
   int              month = date / 100 % 100;
   int              day = date % 100;
   xBool            leap = ( year % 4 == 0 && year % 100 != 0 ) || year % 400 == 0;

   return year >= 1 && year <= 9999 && month >= 1 && month <= 12 && day >= 1 && day <= days[ month - 1 ] + ( month == 2 && leap );
}

/* ---------------------------------------------------------------------------------------------
   Index keys
   --------------------------------------------------------------------------------------------- */

char rddKeyType( const DbKey *key )
{
   if( key->c != NULL )
      return 'C';
   if( key->n != NULL )
      return 'N';
   if( key->d != NULL )
      return 'D';
   if( key->l != NULL )
      return 'L';

   return 0;
}

size_t rddKeyEncode( const RddValue *value, size_t length, size_t decimals, char *output )
{
   char   date[ 9 ];
   size_t used = length;
   size_t i;

   memset( output, 0, length );
   switch( value->type )
   {
   case 'C':
      used = rddTextFit( value->c, strlen( value->c ), length );
      memcpy( output, value->c, used );
      memset( output + used, ' ', length - used );
      break;

   case 'N':
      if( rddNumberFormat( value->n, length, decimals, output ) != RDD_OK )
         memset( output, '*', length );
      for( i = 0; i < length && output[ i ] == ' '; ++i )
         output[ i ] = '0';
      if( i < length && output[ i ] == '-' )
      {
         output[ i ] = '0';
         for( i = 0; i < length; ++i )
         {
            if( output[ i ] >= '0' && output[ i ] <= '9' )
               output[ i ] = ( char )( '0' - ( output[ i ] - '0' ) - 4 );
         }
      }
      break;

   case 'D':
      memcpy( date, "        ", 9 );
      if( value->d != 0 )
         snprintf( date, sizeof( date ), "%08d", value->d );
      memcpy( output, date, MIN( length, ( size_t )8 ) );
      used = MIN( length, ( size_t )8 );
      break;

   case 'L':
      output[ 0 ] = IIF( value->l, 'T', 'F' );
      break;
   }

   return used;
}

void rddKeyDecode( char type, const char *key, size_t length, RddValue *value, char *text )
{
   size_t i;
   int    date = 0;

   memset( value, 0, sizeof( RddValue ) );
   value->type = type;
   value->c = text;
   memcpy( text, key, length );
   text[ length ] = 0;
   switch( type )
   {
   case 'N':
      if( length > 0 && key[ 0 ] == '0' - 4 )
      {
         for( i = 0; i < length; ++i )
         {
            if( text[ i ] != '.' )
               text[ i ] = ( char )( '0' - ( text[ i ] - '0' + 4 ) );
         }
         text[ 0 ] = '-';
      }
      rddNumberParse( text, length, &value->n );
      memcpy( text, key, length );
      break;

   case 'D':
      for( i = 0; i < 8 && i < length && key[ i ] >= '0' && key[ i ] <= '9'; ++i )
         date = date * 10 + key[ i ] - '0';
      value->d = IIF( i == 8, date, 0 );
      break;

   case 'L':
      value->l = length > 0 && key[ 0 ] == 'T';
      break;
   }
}

/* ---------------------------------------------------------------------------------------------
   Field names and aliases
   --------------------------------------------------------------------------------------------- */

static char upper( char value )
{
   return ( char )IIF( value >= 'a' && value <= 'z', value - 'a' + 'A', value );
}

xBool rddNameValid( const char *name, size_t length )
{
   size_t i;

   if( length == 0 || length > RDD_MAX_NAME )
      return F;
   for( i = 0; i < length; ++i )
   {
      char value = upper( name[ i ] );

      if( value != '_' && ! ( value >= 'A' && value <= 'Z' ) && ! ( i != 0 && value >= '0' && value <= '9' ) )
         return F;
   }

   return T;
}

xBool rddNameEqual( const char *left, const char *right )
{
   while( *left != 0 && upper( *left ) == upper( *right ) )
   {
      ++left;
      ++right;
   }

   return *left == 0 && *right == 0;
}

void rddNameCopy( char *destination, const char *source, size_t length )
{
   size_t i;

   for( i = 0; i < length; ++i )
      destination[ i ] = upper( source[ i ] );
   destination[ length ] = 0;
}

/* ---------------------------------------------------------------------------------------------
   Table structure
   --------------------------------------------------------------------------------------------- */

RddStatus rddSchemaCreate( const RddDriver *driver, const DbField *fields, int count, RddSchema **result )
{
   RddSchema *schema;
   size_t     length = 1;
   size_t     header = IIF( driver->standard, 34 + ( size_t )count * 32, 69 + ( size_t )count * 48 );
   int        i;
   int        j;

   if( count < 1 || header > UINT16_MAX )
      return RDD_INVALID_SCHEMA;
   schema = malloc( sizeof( RddSchema ) + count * sizeof( RddField ) );
   schema->count = count;
   for( i = 0; i < count; ++i )
   {
      RddField *field = &schema->fields[ i ];
      size_t    nameLength = strlen( fields[ i ].name );
      char      type = upper( fields[ i ].type );
      int       size = fields[ i ].length;
      int       decimals = IIF( type == 'N', fields[ i ].decimals, 0 );
      xBool     valid = nameLength <= driver->nameLength && rddNameValid( fields[ i ].name, nameLength );

      switch( type )
      {
      case 'C': valid = valid && size >= 1 && size <= IIF( driver->standard, UINT16_MAX, 254 ); break;
      case 'N': valid = valid && size >= 1 && size <= 20 && decimals >= 0 && ( decimals == 0 || decimals + 2 <= size ); break;
      case 'D': size = 8; break;
      case 'L': size = 1; break;
      case 'M': size = 10; break;
      case 'P': size = 10; valid = valid && ! driver->standard; break;
      default: valid = F;
      }
      if( ! valid || length + size > UINT16_MAX )
      {
         free( schema );
         return RDD_INVALID_SCHEMA;
      }
      rddNameCopy( field->name, fields[ i ].name, nameLength );
      field->type = type;
      field->length = ( uint16_t )size;
      field->decimals = ( uint8_t )decimals;
      field->offset = ( uint32_t )length;
      length += size;
      for( j = 0; j < i; ++j )
      {
         if( rddNameEqual( schema->fields[ j ].name, field->name ) )
         {
            free( schema );
            return RDD_DUPLICATE_NAME;
         }
      }
   }
   schema->recordLength = length;
   *result = schema;

   return RDD_OK;
}

int rddSchemaFind( const RddSchema *schema, const char *name )
{
   int i;

   for( i = 0; i < schema->count; ++i )
   {
      if( rddNameEqual( schema->fields[ i ].name, name ) )
         return i + 1;
   }

   return 0;
}

/* ---------------------------------------------------------------------------------------------
   Work area
   --------------------------------------------------------------------------------------------- */

static void blank( RddArea *area, char *record )
{
   memset( record, ' ', area->schema->recordLength );
}

RddStatus rddAreaDefine( RddArea *area, const DbField *fields, int count, uint64_t recordCount )
{
   RddStatus status = rddSchemaCreate( area->driver, fields, count, &area->schema );

   if( status != RDD_OK )
      return status;
   area->record = malloc( area->schema->recordLength );
   area->scratch = malloc( area->schema->recordLength );
   area->values = calloc( count, sizeof( char * ) );
   blank( area, area->record );
   area->recordCount = recordCount;
   area->recNo = recordCount + 1;
   area->bof = T;
   area->eof = T;

   return RDD_OK;
}

RddStatus rddAreaClose( RddArea *area )
{
   RddStatus status = RDD_OK;
   RddStatus closed;
   int       i;

   if( area->table != NULL )
   {
      status = rddAreaCommit( area );
      rddOrderCloseAll( area );
      closed = rddTableClose( area );
      status = IIF( status == RDD_OK, closed, status );
   }
   for( i = 0; area->values != NULL && i < area->schema->count; ++i )
      free( area->values[ i ] );
   free( area->values );
   free( area->structure );
   free( area->filterText );
   free( area->schema );
   free( area->record );
   free( area->scratch );
   free( area->alias );
   free( area );

   return status;
}

RddStatus rddAreaFlush( RddArea *area )
{
   RddStatus status = RDD_OK;

   if( ! area->dirty )
      return RDD_OK;
   if( area->indexes != NULL )
      status = rddOrderPrepare( area );
   if( status == RDD_OK )
      status = rddTableWrite( area, area->recNo, area->record );
   if( status == RDD_OK )
   {
      area->dirty = F;
      if( area->indexes != NULL )
         status = rddOrderApply( area );
      area->appended = F;
   }

   return status;
}

RddStatus rddAreaCommit( RddArea *area )
{
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddTableSync( area );
   if( status == RDD_OK )
      status = rddOrderCommit( area );

   return status;
}

RddStatus rddAreaRecordCount( RddArea *area, uint64_t *count )
{
   RddStatus status = rddTableCount( area, count );

   if( status == RDD_OK )
   {
      area->recordCount = *count;
      if( area->eof )
         area->recNo = *count + 1;
   }

   return status;
}

RddStatus rddAreaGoTo( RddArea *area, uint64_t record )
{
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddAreaRecordCount( area, &area->recordCount );
   if( status != RDD_OK )
      return status;
   area->found = F;
   if( record == 0 || record > area->recordCount )
   {
      blank( area, area->record );
      area->recNo = area->recordCount + 1;
      area->bof = T;
      area->eof = T;
      area->deleted = F;

      return rddRelationsMove( area );
   }
   status = rddTableRead( area, record, area->scratch );
   if( status == RDD_OK && area->scratch[ 0 ] != ' ' && area->scratch[ 0 ] != '*' )
      status = RDD_INVALID_RECORD;
   if( status != RDD_OK )
      return status;
   memcpy( area->record, area->scratch, area->schema->recordLength );
   area->recNo = record;
   area->bof = F;
   area->eof = F;
   area->deleted = area->record[ 0 ] == '*';

   return rddRelationsMove( area );
}

xBool rddAccept( RddArea *area, xBool skipDeleted )
{
   if( skipDeleted && area->deleted )
      return F;

   return area->filter == NULL || rddConditionEval( area, area->filter, area->filterData );
}

static RddStatus boundary( RddArea *area, xBool bottom, xBool skipDeleted )
{
   uint64_t  count;
   uint64_t  record;
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddAreaRecordCount( area, &count );
   if( status != RDD_OK )
      return status;
   record = IIF( bottom, count, 1 );
   while( record != 0 && record <= count )
   {
      status = rddAreaGoTo( area, record );
      if( status != RDD_OK || rddAccept( area, skipDeleted ) )
         return status;
      record = IIF( bottom, record - 1, record + 1 );
   }

   return rddAreaGoTo( area, 0 );
}

RddStatus rddAreaGoTop( RddArea *area, xBool skipDeleted )
{
   if( area->order != NULL )
      return rddOrderBoundary( area, F, skipDeleted );

   return boundary( area, F, skipDeleted );
}

RddStatus rddAreaGoBottom( RddArea *area, xBool skipDeleted )
{
   if( area->order != NULL )
      return rddOrderBoundary( area, T, skipDeleted );

   return boundary( area, T, skipDeleted );
}

RddStatus rddAreaSkip( RddArea *area, int64_t records, xBool skipDeleted )
{
   uint64_t  count;
   uint64_t  remaining;
   uint64_t  record;
   xBool     forward = records > 0;
   xBool     wasBof = area->bof;
   xBool     wasEof = area->eof;
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddAreaRecordCount( area, &count );
   if( status != RDD_OK )
      return status;
   if( records == 0 )
   {
      status = rddAreaGoTo( area, IIF( wasEof, count + 1, area->recNo ) );
      area->bof = wasBof;
      area->eof = wasEof;

      return status;
   }
   if( area->order != NULL )
      return rddOrderSkip( area, records, skipDeleted );
   if( count == 0 )
   {
      status = rddAreaGoTo( area, 0 );
      if( forward )
         area->bof = F;
      else
         area->eof = F;

      return status;
   }
   if( forward && wasEof )
   {
      area->bof = F;

      return RDD_OK;
   }
   record = IIF( wasEof, count + 1, area->recNo );
   remaining = IIF( forward, ( uint64_t )records, ( uint64_t )( -( records + 1 ) ) + 1 );
   while( remaining != 0 )
   {
      if( forward )
         ++record;
      else if( record != 0 )
         --record;
      if( record == 0 )
      {
         status = rddAreaGoTop( area, skipDeleted );
         area->bof = T;
         area->eof = F;

         return status;
      }
      if( record > count )
      {
         status = rddAreaGoTo( area, count + 1 );
         area->bof = F;

         return status;
      }
      status = rddAreaGoTo( area, record );
      if( status != RDD_OK )
         return status;
      if( rddAccept( area, skipDeleted ) )
         --remaining;
   }

   return RDD_OK;
}

RddStatus rddAreaAppend( RddArea *area, xBool releaseLocks )
{
   uint64_t  record = 0;
   RddStatus status = IIF( area->readOnly, RDD_READ_ONLY, RDD_OK );

   if( status == RDD_OK )
      status = rddAreaFlush( area );
   if( status != RDD_OK )
      return status;
   blank( area, area->scratch );
   status = rddTableAppend( area, area->scratch, &record, releaseLocks );
   if( status != RDD_OK )
      return status;
   memcpy( area->record, area->scratch, area->schema->recordLength );
   area->recordCount = record;
   area->recNo = record;
   area->bof = F;
   area->eof = F;
   area->found = F;
   area->deleted = F;
   area->dirty = area->indexes != NULL;
   area->appended = area->indexes != NULL;

   return RDD_OK;
}

RddStatus rddAreaPack( RddArea *area, xBool zap )
{
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = IIF( zap, rddTableZap( area ), rddTablePack( area ) );
   if( status == RDD_OK && area->indexes != NULL )
      status = rddOrderRebuild( area, NULL );
   if( status == RDD_OK )
      status = rddAreaGoTo( area, 0 );

   return status;
}

RddStatus rddCheckWrite( RddArea *area )
{
   if( area->readOnly )
      return RDD_READ_ONLY;
   if( area->eof )
      return RDD_NO_RECORD;

   return rddTableCheckWrite( area, area->recNo );
}

RddStatus rddAreaDelete( RddArea *area, xBool deleted )
{
   RddStatus status = rddCheckWrite( area );
   char      marker = IIF( deleted, '*', ' ' );

   if( status == RDD_OK && area->record[ 0 ] != marker )
   {
      area->record[ 0 ] = marker;
      area->deleted = deleted;
      area->dirty = T;
   }

   return status;
}

RddStatus rddAreaLock( RddArea *area, uint64_t record )
{
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddTableLock( area, record );
   if( status == RDD_OK && ! area->eof && ( record == 0 || record == area->recNo ) )
      status = rddAreaGoTo( area, area->recNo );

   return status;
}

RddStatus rddAreaUnlock( RddArea *area, uint64_t record )
{
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = rddTableUnlock( area, record );

   return status;
}
