/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-table.c
 *
 */

#include "xdev-rdd-internal.h"

struct RddTable
{
   const RddDriver *driver;
   RddFile         *file;
   RddMemo         *memo;
   char            *path;
   uint64_t        *locks;
   int              lockCount;
   unsigned char    header[ 32 ];
   uint16_t         headerLength;
   uint16_t         recordLength;
   uint32_t         recordCount;
   xBool            shared;
   xBool            readOnly;
   xBool            fileLocked;
   xBool            poisoned;
};

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static uint16_t get16( const unsigned char *data )
{
   return ( uint16_t )( data[ 0 ] | data[ 1 ] << 8 );
}

static void put16( unsigned char *data, uint16_t value )
{
   data[ 0 ] = ( unsigned char )value;
   data[ 1 ] = ( unsigned char )( value >> 8 );
}

static void put32( unsigned char *data, uint32_t value )
{
   data[ 0 ] = ( unsigned char )value;
   data[ 1 ] = ( unsigned char )( value >> 8 );
   data[ 2 ] = ( unsigned char )( value >> 16 );
   data[ 3 ] = ( unsigned char )( value >> 24 );
}

static void date( unsigned char *header )
{
   time_t     now = time( NULL );
   struct tm *today = localtime( &now );

   header[ 1 ] = ( unsigned char )today->tm_year;
   header[ 2 ] = ( unsigned char )( today->tm_mon + 1 );
   header[ 3 ] = ( unsigned char )today->tm_mday;
}

static RddStatus readTable( RddTable *table, void *buffer, size_t length, int64_t offset )
{
   return IIF( rddSysFileReadAt( table->file, buffer, length, offset ), RDD_OK, RDD_READ_ERROR );
}

static RddStatus writeTable( RddTable *table, const void *buffer, size_t length, int64_t offset )
{
   return IIF( rddSysFileWriteAt( table->file, buffer, length, offset ), RDD_OK, RDD_WRITE_ERROR );
}

static int64_t recordOffset( const RddTable *table, uint64_t record )
{
   return table->headerLength + ( int64_t )( record - 1 ) * table->recordLength;
}

static char *memoFilePath( const char *path )
{
   const char *base = path;
   const char *position;
   const char *extension;
   size_t      length;
   char       *memo;

   for( position = path; *position; ++position )
   {
      if( *position == '/' || *position == '\\' || *position == ':' )
         base = position + 1;
   }
   extension = strrchr( base, '.' );
   length = IIF( extension != NULL, ( size_t )( extension - path ), strlen( path ) );
   memo = malloc( length + 5 );
   memcpy( memo, path, length );
   memcpy( memo + length, ".dbt", 5 );

   return memo;
}

/* ---------------------------------------------------------------------------------------------
   Locks
   --------------------------------------------------------------------------------------------- */

xBool rddLockWait( RddFile *file, int64_t offset, int64_t length, xBool shared, int wait )
{
   int waited = 0;

   while( ! rddSysFileLock( file, offset, length, shared ) )
   {
      if( waited >= wait )
         return F;
      rddSysSleep( 10 );
      waited += 10;
   }

   return T;
}

static RddStatus headerEnter( RddTable *table )
{
   if( table->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( table->shared && ! rddLockWait( table->file, table->driver->lockBase, 1, F, RDD_LOCK_WAIT ) )
      return RDD_LOCK_FAILED;

   return RDD_OK;
}

static RddStatus headerLeave( RddTable *table, RddStatus status )
{
   if( table->shared && ! rddSysFileUnlock( table->file, table->driver->lockBase, 1 ) )
   {
      table->poisoned = T;
      status = IIF( status == RDD_OK, RDD_LOCK_FAILED, status );
   }

   return status;
}

static xBool locked( const RddTable *table, uint64_t record )
{
   int i;

   for( i = 0; i < table->lockCount; ++i )
   {
      if( table->locks[ i ] == record )
         return T;
   }

   return F;
}

static RddStatus lockRecord( RddTable *table, uint64_t record )
{
   if( ! table->shared || table->fileLocked || locked( table, record ) )
      return RDD_OK;
   if( ! rddLockWait( table->file, table->driver->lockBase + ( int64_t )record, 1, F, 0 ) )
      return RDD_LOCK_FAILED;
   table->locks = realloc( table->locks, ( table->lockCount + 1 ) * sizeof( uint64_t ) );
   table->locks[ table->lockCount++ ] = record;

   return RDD_OK;
}

static RddStatus unlockRecords( RddTable *table, uint64_t record )
{
   int i = 0;

   while( i < table->lockCount )
   {
      if( record == 0 || table->locks[ i ] == record )
      {
         if( ! rddSysFileUnlock( table->file, table->driver->lockBase + ( int64_t )table->locks[ i ], 1 ) )
            return RDD_LOCK_FAILED;
         table->locks[ i ] = table->locks[ --table->lockCount ];
      }
      else
         ++i;
   }

   return RDD_OK;
}

/* ---------------------------------------------------------------------------------------------
   Header
   --------------------------------------------------------------------------------------------- */

static RddStatus validate( const RddDriver *driver, const unsigned char *header )
{
   if( driver->standard && header[ 0 ] != 0x03 && header[ 0 ] != 0x83 )
      return RDD_UNSUPPORTED_FORMAT;
   if( ! driver->standard && ( ( header[ 0 ] != 0x04 && header[ 0 ] != 0x8C ) || header[ 15 ] != 0 || ( header[ 28 ] & ~1 ) != 0 || header[ 29 ] != 0 ) )
      return RDD_UNSUPPORTED_FORMAT;
   if( get16( header + 8 ) < IIF( driver->standard, 65, 117 ) || get16( header + 10 ) < 2 )
      return RDD_CORRUPT_FILE;

   return RDD_OK;
}

static RddStatus refresh( RddTable *table, xBool complete )
{
   unsigned char header[ 32 ];
   unsigned char end;
   int64_t       size;
   int64_t       records;
   int64_t       remainder;
   RddStatus     status = readTable( table, header, sizeof( header ), 0 );

   if( status == RDD_OK )
      status = validate( table->driver, header );
   if( status != RDD_OK )
      return status;
   if( get16( header + 8 ) != table->headerLength || get16( header + 10 ) != table->recordLength || header[ 0 ] != table->header[ 0 ] )
      return RDD_CORRUPT_FILE;
   size = rddSysFileSize( table->file );
   if( size < 0 )
      return RDD_READ_ERROR;
   if( size < table->headerLength )
      return RDD_CORRUPT_FILE;
   records = ( size - table->headerLength ) / table->recordLength;
   remainder = ( size - table->headerLength ) % table->recordLength;
   if( records > UINT32_MAX || ( complete && remainder > 1 ) )
      return RDD_CORRUPT_FILE;
   if( complete && remainder == 1 )
   {
      status = readTable( table, &end, 1, size - 1 );
      if( status != RDD_OK )
         return status;
      if( end != 0x1A )
         return RDD_CORRUPT_FILE;
   }
   memcpy( table->header, header, sizeof( header ) );
   table->recordCount = ( uint32_t )records;

   return RDD_OK;
}

static RddStatus publish( RddTable *table, uint32_t count )
{
   unsigned char header[ 32 ];
   RddStatus     status;

   memcpy( header, table->header, sizeof( header ) );
   date( header );
   put32( header + 4, count );
   header[ 14 ] = 0;
   status = writeTable( table, header, sizeof( header ), 0 );
   if( status == RDD_OK )
   {
      memcpy( table->header, header, sizeof( header ) );
      table->recordCount = count;
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Create, open and close
   --------------------------------------------------------------------------------------------- */

RddStatus rddTableCreate( const RddDriver *driver, const char *path, const RddSchema *schema )
{
   xBool          standard = driver->standard;
   size_t         base = IIF( standard, 32, 68 );
   size_t         width = IIF( standard, 32, 48 );
   size_t         headerLength = base + ( size_t )schema->count * width + IIF( standard, 2, 1 );
   unsigned char *header = calloc( headerLength + 1, 1 );
   xBool          memo = F;
   RddStatus      status = RDD_OK;
   RddFile       *file;
   char          *memoPath;
   int            i;

   for( i = 0; i < schema->count; ++i )
   {
      const RddField *field = &schema->fields[ i ];
      unsigned char  *descriptor = header + base + ( size_t )i * width;

      memo = memo || field->type == 'M' || field->type == 'P';
      memcpy( descriptor, field->name, strlen( field->name ) );
      if( standard )
      {
         descriptor[ 11 ] = ( unsigned char )field->type;
         descriptor[ 16 ] = ( unsigned char )field->length;
         descriptor[ 17 ] = ( unsigned char )IIF( field->type == 'C', field->length >> 8, field->decimals );
      }
      else
      {
         descriptor[ 32 ] = ( unsigned char )IIF( field->type == 'P', 'B', field->type );
         descriptor[ 33 ] = ( unsigned char )field->length;
         descriptor[ 34 ] = field->decimals;
      }
   }
   header[ 0 ] = ( unsigned char )IIF( standard, IIF( memo, 0x83, 0x03 ), IIF( memo, 0x8C, 0x04 ) );
   date( header );
   put16( header + 8, ( uint16_t )headerLength );
   put16( header + 10, ( uint16_t )schema->recordLength );
   header[ base + ( size_t )schema->count * width ] = 0x0D;
   header[ headerLength ] = 0x1A;

   file = rddSysFileCreate( path );
   if( file == NULL )
      status = RDD_CREATE_ERROR;
   else
   {
      if( ! rddSysFileWriteAt( file, header, headerLength + 1, 0 ) || ! rddSysFileCommit( file ) )
         status = RDD_WRITE_ERROR;
      if( ! rddSysFileClose( file ) && status == RDD_OK )
         status = RDD_CLOSE_ERROR;
   }
   if( status == RDD_OK && memo )
   {
      memoPath = memoFilePath( path );
      status = rddMemoCreate( driver, memoPath );
      free( memoPath );
   }
   free( header );

   return status;
}

static RddStatus load( RddArea *area, const char *path )
{
   RddTable      *table = area->table;
   xBool          standard = table->driver->standard;
   size_t         base = IIF( standard, 32, 68 );
   size_t         width = IIF( standard, 32, 48 );
   size_t         nameLimit = IIF( standard, 11, RDD_MAX_NAME );
   unsigned char *buffer = NULL;
   DbField       *fields = NULL;
   char          *names = NULL;
   char          *memoPath;
   size_t         length;
   size_t         position = 0;
   size_t         capacity;
   int            count = 0;
   xBool          memo = F;
   RddStatus      status = readTable( table, table->header, sizeof( table->header ), 0 );

   if( status == RDD_OK )
      status = validate( table->driver, table->header );
   if( status != RDD_OK )
      return status;
   table->headerLength = get16( table->header + 8 );
   table->recordLength = get16( table->header + 10 );
   status = refresh( table, T );
   if( status != RDD_OK )
      return status;

   length = table->headerLength - base;
   capacity = ( length - 1 ) / width;
   buffer = malloc( length );
   fields = malloc( capacity * sizeof( DbField ) );
   names = malloc( capacity * ( RDD_MAX_NAME + 1 ) );
   status = readTable( table, buffer, length, ( int64_t )base );
   while( status == RDD_OK && position < length && buffer[ position ] != 0x0D )
   {
      unsigned char *descriptor = buffer + position;
      char          *name = names + count * ( RDD_MAX_NAME + 1 );
      size_t         nameLength = 0;

      if( ( size_t )count >= capacity || length - position < width + 1 )
         status = RDD_CORRUPT_FILE;
      else
      {
         while( nameLength < nameLimit && descriptor[ nameLength ] != 0 )
            ++nameLength;
         memcpy( name, descriptor, nameLength );
         name[ nameLength ] = 0;
         fields[ count ].name = name;
         if( standard )
         {
            fields[ count ].type = ( char )descriptor[ 11 ];
            fields[ count ].length = descriptor[ 16 ] + IIF( descriptor[ 11 ] == 'C', descriptor[ 17 ] << 8, 0 );
            fields[ count ].decimals = IIF( descriptor[ 11 ] == 'C', 0, descriptor[ 17 ] );
         }
         else
         {
            fields[ count ].type = ( char )IIF( descriptor[ 32 ] == 'B', 'P', descriptor[ 32 ] );
            fields[ count ].length = descriptor[ 33 ];
            fields[ count ].decimals = descriptor[ 34 ];
            if( ( fields[ count ].type == 'M' || fields[ count ].type == 'P' ) && table->header[ 0 ] != 0x8C )
               status = RDD_UNSUPPORTED_FORMAT;
         }
         memo = memo || fields[ count ].type == 'M' || fields[ count ].type == 'P';
         ++count;
         position += width;
      }
   }
   if( status == RDD_OK && ( position >= length || count == 0 ) )
      status = RDD_CORRUPT_FILE;
   if( status == RDD_OK )
   {
      status = rddAreaDefine( area, fields, count, table->recordCount );
      if( status == RDD_INVALID_SCHEMA || status == RDD_DUPLICATE_NAME )
         status = RDD_UNSUPPORTED_FORMAT;
   }
   if( status == RDD_OK && area->schema->recordLength != table->recordLength )
      status = RDD_CORRUPT_FILE;
   if( status == RDD_OK && memo )
   {
      memoPath = memoFilePath( path );
      status = rddMemoOpen( table->driver, memoPath, table->shared, table->readOnly, &table->memo );
      free( memoPath );
   }
   free( buffer );
   free( fields );
   free( names );

   return status;
}

RddStatus rddTableOpen( RddArea *area, const char *path, xBool shared, xBool readOnly )
{
   RddFile  *file = rddSysFileOpen( path, shared, readOnly );
   RddStatus status;

   if( file == NULL )
      return RDD_OPEN_ERROR;
   area->table = calloc( 1, sizeof( RddTable ) );
   area->table->driver = area->driver;
   area->table->file = file;
   area->table->path = memcpy( malloc( strlen( path ) + 1 ), path, strlen( path ) + 1 );
   area->table->shared = shared;
   area->table->readOnly = readOnly;
   status = headerEnter( area->table );
   if( status == RDD_OK )
      status = headerLeave( area->table, load( area, path ) );
   if( status != RDD_OK )
      rddTableClose( area );

   return status;
}

RddStatus rddTableClose( RddArea *area )
{
   RddTable *table = area->table;
   RddStatus status = RDD_OK;

   rddTableUnlock( area, 0 );
   if( table->memo != NULL )
      status = rddMemoClose( table->memo );
   if( ! rddSysFileClose( table->file ) && status == RDD_OK )
      status = RDD_CLOSE_ERROR;
   free( table->locks );
   free( table->path );
   free( table );
   area->table = NULL;

   return status;
}

RddStatus rddTableSync( RddArea *area )
{
   RddTable *table = area->table;
   RddStatus status = IIF( table->poisoned, RDD_RECOVERY_REQUIRED, RDD_OK );

   if( status != RDD_OK || table->readOnly )
      return status;
   if( table->memo != NULL )
      status = rddMemoSync( table->memo );
   if( status == RDD_OK && ! rddSysFileCommit( table->file ) )
      status = RDD_WRITE_ERROR;
   table->poisoned = status != RDD_OK;

   return status;
}

RddMemo *rddTableMemo( RddArea *area )
{
   return area->table->memo;
}

/* ---------------------------------------------------------------------------------------------
   Records
   --------------------------------------------------------------------------------------------- */

RddStatus rddTableCount( RddArea *area, uint64_t *count )
{
   RddTable *table = area->table;
   RddStatus status = IIF( table->poisoned, RDD_RECOVERY_REQUIRED, RDD_OK );

   if( status == RDD_OK && table->shared )
      status = refresh( table, F );
   if( status == RDD_OK )
      *count = table->recordCount;

   return status;
}

RddStatus rddTableCheckWrite( RddArea *area, uint64_t record )
{
   RddTable *table = area->table;

   if( table->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( table->readOnly )
      return RDD_READ_ONLY;
   if( table->shared && ! table->fileLocked && ! locked( table, record ) )
      return RDD_RECORD_UNLOCKED;

   return RDD_OK;
}

RddStatus rddTableRead( RddArea *area, uint64_t record, char *buffer )
{
   RddTable *table = area->table;

   if( table->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( record == 0 || record > table->recordCount )
      return RDD_INVALID_RECORD;

   return readTable( table, buffer, table->recordLength, recordOffset( table, record ) );
}

RddStatus rddTableWrite( RddArea *area, uint64_t record, const char *buffer )
{
   RddTable *table = area->table;
   RddStatus status = rddTableCheckWrite( area, record );

   if( status == RDD_OK && buffer[ 0 ] != ' ' && buffer[ 0 ] != '*' )
      status = RDD_INVALID_RECORD;
   if( status == RDD_OK )
      status = headerEnter( table );
   if( status != RDD_OK )
      return status;
   if( table->shared )
      status = refresh( table, T );
   if( status == RDD_OK && ( record == 0 || record > table->recordCount ) )
      status = RDD_INVALID_RECORD;
   if( status == RDD_OK )
   {
      status = writeTable( table, buffer, table->recordLength, recordOffset( table, record ) );
      if( status == RDD_OK )
         status = publish( table, table->recordCount );
      table->poisoned = status != RDD_OK;
   }

   return headerLeave( table, status );
}

RddStatus rddTableAppend( RddArea *area, const char *buffer, uint64_t *record, xBool releaseLocks )
{
   RddTable     *table = area->table;
   unsigned char end = 0x1A;
   uint64_t      next;
   int64_t       offset;
   RddStatus     status = RDD_OK;

   if( table->readOnly )
      return RDD_READ_ONLY;
   if( releaseLocks && table->shared && ! table->fileLocked )
      status = unlockRecords( table, 0 );
   if( status == RDD_OK )
      status = headerEnter( table );
   if( status != RDD_OK )
      return status;
   if( table->shared )
      status = refresh( table, T );
   next = ( uint64_t )table->recordCount + 1;
   if( status == RDD_OK && next > UINT32_MAX )
      status = RDD_FIELD_OVERFLOW;
   if( status == RDD_OK )
      status = lockRecord( table, next );
   if( status == RDD_OK )
   {
      offset = recordOffset( table, next );
      status = writeTable( table, buffer, table->recordLength, offset );
      if( status == RDD_OK )
         status = writeTable( table, &end, 1, offset + table->recordLength );
      if( status == RDD_OK )
         status = publish( table, ( uint32_t )next );
      table->poisoned = status != RDD_OK;
   }
   status = headerLeave( table, status );
   if( status == RDD_OK )
      *record = next;

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Record and file locks
   --------------------------------------------------------------------------------------------- */

RddStatus rddTableLock( RddArea *area, uint64_t record )
{
   RddTable *table = area->table;
   uint64_t  count;
   RddStatus status;

   if( record != 0 )
   {
      status = rddTableCount( area, &count );
      if( status == RDD_OK && record > count )
         status = RDD_INVALID_RECORD;
      if( status == RDD_OK )
         status = lockRecord( table, record );

      return status;
   }
   if( ! table->shared || table->fileLocked )
      return RDD_OK;
   status = unlockRecords( table, 0 );
   if( status != RDD_OK )
      return status;
   if( ! rddLockWait( table->file, table->driver->lockBase + 1, table->driver->fileLockLength, F, 0 ) )
      return RDD_LOCK_FAILED;
   table->fileLocked = T;

   return RDD_OK;
}

xBool rddTableExclusive( RddArea *area )
{
   return ! area->table->shared || area->table->fileLocked;
}

RddStatus rddTableUnlock( RddArea *area, uint64_t record )
{
   RddTable *table = area->table;
   RddStatus status = unlockRecords( table, record );

   if( status == RDD_OK && record == 0 && table->fileLocked )
   {
      if( ! rddSysFileUnlock( table->file, table->driver->lockBase + 1, table->driver->fileLockLength ) )
         return RDD_LOCK_FAILED;
      table->fileLocked = F;
   }

   return status;
}

const uint64_t *rddTableLocks( RddArea *area, int *count )
{
   *count = area->table->lockCount;

   return area->table->locks;
}

/* ---------------------------------------------------------------------------------------------
   Table information
   --------------------------------------------------------------------------------------------- */

int rddTableHeaderLength( RddArea *area )
{
   return area->table->headerLength;
}

int rddTableUpdated( RddArea *area )
{
   const unsigned char *header = area->table->header;

   return ( header[ 1 ] + 1900 ) * 10000 + header[ 2 ] * 100 + header[ 3 ];
}

/* ---------------------------------------------------------------------------------------------
   PACK and ZAP
   --------------------------------------------------------------------------------------------- */

static RddStatus exclusive( RddTable *table )
{
   if( table->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( table->readOnly )
      return RDD_READ_ONLY;
   if( table->shared )
      return RDD_SHARED_OPERATION;

   return refresh( table, T );
}

static char *withSuffix( const char *path, const char *suffix )
{
   size_t length = strlen( path );
   char  *result = malloc( length + strlen( suffix ) + 1 );

   memcpy( result, path, length );
   strcpy( result + length, suffix );

   return result;
}

static RddStatus replace( RddFile *target, const char *path )
{
   RddFile  *source = rddSysFileOpen( path, F, T );
   char     *buffer;
   int64_t   size;
   int64_t   offset = 0;
   size_t    chunk;
   RddStatus status = RDD_OK;

   if( source == NULL )
      return RDD_OPEN_ERROR;
   buffer = malloc( 65536 );
   size = rddSysFileSize( source );
   if( size < 0 )
      status = RDD_READ_ERROR;
   while( status == RDD_OK && offset < size )
   {
      chunk = ( size_t )MIN( size - offset, ( int64_t )65536 );
      if( ! rddSysFileReadAt( source, buffer, chunk, offset ) )
         status = RDD_READ_ERROR;
      else if( ! rddSysFileWriteAt( target, buffer, chunk, offset ) )
         status = RDD_WRITE_ERROR;
      offset += ( int64_t )chunk;
   }
   if( status == RDD_OK && ( ! rddSysFileTrunc( target, size ) || ! rddSysFileCommit( target ) ) )
      status = RDD_WRITE_ERROR;
   free( buffer );
   rddSysFileClose( source );

   return status;
}

static RddStatus compact( RddArea *area, const char *path, const char *memoPath, uint32_t *count )
{
   RddTable     *table = area->table;
   RddFile      *file = rddSysFileCreate( path );
   RddMemo      *memo = NULL;
   unsigned char header[ 32 ];
   unsigned char end = 0x1A;
   char         *buffer = malloc( MAX( table->headerLength, table->recordLength ) );
   RddText       text;
   uint64_t      record;
   RddStatus     status = RDD_OK;
   int           i;

   *count = 0;
   if( file == NULL )
      status = RDD_CREATE_ERROR;
   if( status == RDD_OK && table->memo != NULL )
      status = rddMemoCreate( table->driver, memoPath );
   if( status == RDD_OK && table->memo != NULL )
      status = rddMemoOpen( table->driver, memoPath, F, F, &memo );
   if( status == RDD_OK )
      status = readTable( table, buffer, table->headerLength, 0 );
   if( status == RDD_OK && ! rddSysFileWriteAt( file, buffer, table->headerLength, 0 ) )
      status = RDD_WRITE_ERROR;
   for( record = 1; status == RDD_OK && record <= table->recordCount; ++record )
   {
      status = readTable( table, buffer, table->recordLength, recordOffset( table, record ) );
      if( status != RDD_OK || buffer[ 0 ] == '*' )
         continue;
      for( i = 0; status == RDD_OK && memo != NULL && i < area->schema->count; ++i )
      {
         RddField *field = &area->schema->fields[ i ];

         if( field->type != 'M' && field->type != 'P' )
            continue;
         status = rddMemoRead( table->memo, buffer + field->offset, &text );
         memset( buffer + field->offset, ' ', field->length );
         if( status == RDD_OK )
         {
            status = rddMemoWrite( memo, text.data, text.length, buffer + field->offset );
            free( text.data );
         }
      }
      ++*count;
      if( status == RDD_OK && ! rddSysFileWriteAt( file, buffer, table->recordLength, recordOffset( table, *count ) ) )
         status = RDD_WRITE_ERROR;
   }
   if( status == RDD_OK )
   {
      memcpy( header, table->header, sizeof( header ) );
      date( header );
      put32( header + 4, *count );
      header[ 14 ] = 0;
      if( ! rddSysFileWriteAt( file, &end, 1, recordOffset( table, *count + 1 ) ) || ! rddSysFileWriteAt( file, header, sizeof( header ), 0 ) || ! rddSysFileCommit( file ) )
         status = RDD_WRITE_ERROR;
   }
   if( memo != NULL && rddMemoClose( memo ) != RDD_OK && status == RDD_OK )
      status = RDD_CLOSE_ERROR;
   if( file != NULL && ! rddSysFileClose( file ) && status == RDD_OK )
      status = RDD_CLOSE_ERROR;
   free( buffer );

   return status;
}

RddStatus rddTablePack( RddArea *area )
{
   RddTable *table = area->table;
   char     *memoPath = memoFilePath( table->path );
   char     *path = withSuffix( table->path, ".tmp" );
   char     *packedMemo = withSuffix( memoPath, ".tmp" );
   uint32_t  count = 0;
   RddStatus status = exclusive( table );

   if( status == RDD_OK )
   {
      status = compact( area, path, packedMemo, &count );
      if( status == RDD_OK )
      {
         status = replace( table->file, path );
         if( status == RDD_OK && table->memo != NULL )
            status = replace( rddMemoFile( table->memo ), packedMemo );
         if( status == RDD_OK )
            status = refresh( table, T );
         table->poisoned = status != RDD_OK;
      }
      if( ! table->poisoned )
      {
         rddSysFileDelete( path );
         rddSysFileDelete( packedMemo );
      }
   }
   free( memoPath );
   free( path );
   free( packedMemo );

   return status;
}

RddStatus rddTableZap( RddArea *area )
{
   RddTable     *table = area->table;
   unsigned char end = 0x1A;
   RddStatus     status = exclusive( table );

   if( status != RDD_OK )
      return status;
   status = writeTable( table, &end, 1, table->headerLength );
   if( status == RDD_OK && ! rddSysFileTrunc( table->file, table->headerLength + 1 ) )
      status = RDD_WRITE_ERROR;
   if( status == RDD_OK )
      status = publish( table, 0 );
   if( status == RDD_OK && table->memo != NULL )
      status = rddMemoZap( table->memo );
   if( status == RDD_OK && ! rddSysFileCommit( table->file ) )
      status = RDD_WRITE_ERROR;
   table->poisoned = status != RDD_OK;

   return status;
}
