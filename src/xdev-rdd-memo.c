/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-memo.c
 *
 */

#include "xdev-rdd-internal.h"

enum
{
   RDD_MEMO_BLOCK = 64,
   RDD_DBT_BLOCK = 512
};

struct RddMemo
{
   RddFile *file;
   uint32_t blockSize;
   xBool    standard;
   xBool    shared;
   xBool    readOnly;
   xBool    poisoned;
};

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static uint32_t get32( const unsigned char *data )
{
   return data[ 0 ] | ( uint32_t )data[ 1 ] << 8 | ( uint32_t )data[ 2 ] << 16 | ( uint32_t )data[ 3 ] << 24;
}

static void store( unsigned char *data, uint32_t value )
{
   data[ 0 ] = ( unsigned char )value;
   data[ 1 ] = ( unsigned char )( value >> 8 );
   data[ 2 ] = ( unsigned char )( value >> 16 );
   data[ 3 ] = ( unsigned char )( value >> 24 );
}

static RddStatus readMemo( RddMemo *memo, void *buffer, size_t length, int64_t offset )
{
   return IIF( rddSysFileReadAt( memo->file, buffer, length, offset ), RDD_OK, RDD_READ_ERROR );
}

static RddStatus writeMemo( RddMemo *memo, const void *buffer, size_t length, int64_t offset )
{
   return IIF( rddSysFileWriteAt( memo->file, buffer, length, offset ), RDD_OK, RDD_WRITE_ERROR );
}

static RddStatus enter( RddMemo *memo, xBool write )
{
   if( memo->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( write && memo->readOnly )
      return RDD_READ_ONLY;
   if( memo->shared && ! rddLockWait( memo->file, 0, 1, ! write, RDD_LOCK_WAIT ) )
      return RDD_LOCK_FAILED;

   return RDD_OK;
}

static RddStatus leave( RddMemo *memo, RddStatus status )
{
   if( memo->shared && ! rddSysFileUnlock( memo->file, 0, 1 ) )
   {
      memo->poisoned = T;
      status = IIF( status == RDD_OK, RDD_LOCK_FAILED, status );
   }

   return status;
}

static RddStatus blockFromPointer( const char *pointer, uint32_t *block )
{
   const unsigned char *data = ( const unsigned char * )pointer;
   uint64_t             number = 0;
   int                  i;

   *block = 0;
   if( data[ 0 ] == 0 )
      return RDD_OK;
   for( i = 0; i < 10; ++i )
   {
      if( data[ i ] >= '0' && data[ i ] <= '9' )
         number = number * 10 + data[ i ] - '0';
      else if( data[ i ] != ' ' || number != 0 )
         return RDD_CORRUPT_FILE;
   }
   if( number > UINT32_MAX )
      return RDD_CORRUPT_FILE;
   *block = ( uint32_t )number;

   return RDD_OK;
}

static void encode( uint32_t block, char *pointer )
{
   int position;

   memset( pointer, ' ', 10 );
   for( position = 9; block != 0; --position )
   {
      pointer[ position ] = ( char )( '0' + block % 10 );
      block /= 10;
   }
}

static RddStatus blockHeader( RddMemo *memo, int64_t size, int64_t offset, uint32_t *length )
{
   unsigned char header[ 8 ];
   RddStatus     status;

   if( size - offset < 8 )
      return RDD_CORRUPT_FILE;
   status = readMemo( memo, header, sizeof( header ), offset );
   if( status != RDD_OK )
      return status;
   *length = get32( header + 4 );
   if( memcmp( header, "\xFF\xFF\x08\x00", 4 ) != 0 || *length < 8 || *length - 8 > size - offset - 8 )
      return RDD_CORRUPT_FILE;
   *length -= 8;

   return RDD_OK;
}

static RddStatus textLength( RddMemo *memo, int64_t size, int64_t offset, uint32_t *length )
{
   unsigned char block[ RDD_DBT_BLOCK ];
   uint64_t      total = 0;
   size_t        chunk;
   size_t        i;
   RddStatus     status;

   *length = 0;
   if( offset >= size )
      return RDD_CORRUPT_FILE;
   while( offset < size )
   {
      chunk = ( size_t )MIN( size - offset, ( int64_t )sizeof( block ) );
      status = readMemo( memo, block, chunk, offset );
      if( status != RDD_OK )
         return status;
      i = 0;
      while( i < chunk && block[ i ] != 0x1A )
         ++i;
      total += i;
      if( total > INT32_MAX )
         return RDD_TEXT_OVERFLOW;
      if( i < chunk )
         break;
      offset += ( int64_t )chunk;
   }
   *length = ( uint32_t )total;

   return RDD_OK;
}

static RddStatus storedLength( RddMemo *memo, int64_t size, int64_t offset, uint32_t *length )
{
   if( memo->standard )
      return textLength( memo, size, offset, length );

   return blockHeader( memo, size, offset, length );
}

static uint64_t blockCount( const RddMemo *memo, uint64_t length )
{
   return ( length + IIF( memo->standard, 2, 8 ) + memo->blockSize - 1 ) / memo->blockSize;
}

/* ---------------------------------------------------------------------------------------------
   Create, open and close
   --------------------------------------------------------------------------------------------- */

RddStatus rddMemoCreate( const RddDriver *driver, const char *path )
{
   unsigned char header[ RDD_DBT_BLOCK ] = { 0 };
   const char   *base = path;
   const char   *position;
   RddFile      *file = rddSysFileCreate( path );
   RddStatus     status = RDD_OK;
   int           i;

   if( file == NULL )
      return RDD_CREATE_ERROR;
   store( header, 1 );
   if( ! driver->standard )
   {
      for( position = path; *position; ++position )
      {
         if( *position == '/' || *position == '\\' || *position == ':' )
            base = position + 1;
      }
      for( i = 0; i < 8 && base[ i ] != 0 && base[ i ] != '.'; ++i )
         header[ 8 + i ] = ( unsigned char )IIF( base[ i ] >= 'a' && base[ i ] <= 'z', base[ i ] - 'a' + 'A', base[ i ] );
      store( header + 4, RDD_MEMO_BLOCK );
      header[ 20 ] = RDD_MEMO_BLOCK;
   }
   if( ! rddSysFileWriteAt( file, header, IIF( driver->standard, RDD_DBT_BLOCK, RDD_MEMO_BLOCK ), 0 ) || ! rddSysFileCommit( file ) )
      status = RDD_WRITE_ERROR;
   if( ! rddSysFileClose( file ) && status == RDD_OK )
      status = RDD_CLOSE_ERROR;

   return status;
}

RddStatus rddMemoOpen( const RddDriver *driver, const char *path, xBool shared, xBool readOnly, RddMemo **result )
{
   unsigned char header[ 64 ];
   RddFile      *file = rddSysFileOpen( path, shared, readOnly );
   RddMemo      *memo;
   int64_t       size;
   RddStatus     status;

   if( file == NULL )
      return RDD_OPEN_ERROR;
   memo = calloc( 1, sizeof( RddMemo ) );
   memo->file = file;
   memo->standard = driver->standard;
   memo->shared = shared;
   memo->readOnly = readOnly;
   status = enter( memo, F );
   if( status == RDD_OK )
   {
      size = rddSysFileSize( file );
      if( size < 0 )
         status = RDD_READ_ERROR;
      else if( size < ( int64_t )sizeof( header ) )
         status = RDD_CORRUPT_FILE;
      else
         status = readMemo( memo, header, sizeof( header ), 0 );
      if( status == RDD_OK )
      {
         memo->blockSize = IIF( memo->standard, RDD_DBT_BLOCK, header[ 20 ] | ( uint32_t )header[ 21 ] << 8 );
         if( memo->blockSize < 64 )
            status = RDD_UNSUPPORTED_FORMAT;
         else if( get32( header ) < 1 || size < memo->blockSize || ( uint64_t )size > ( uint64_t )UINT32_MAX * memo->blockSize )
            status = RDD_CORRUPT_FILE;
      }
      status = leave( memo, status );
   }
   if( status == RDD_OK )
      *result = memo;
   else
      rddMemoClose( memo );

   return status;
}

RddStatus rddMemoClose( RddMemo *memo )
{
   xBool closed = rddSysFileClose( memo->file );

   free( memo );

   return IIF( closed, RDD_OK, RDD_CLOSE_ERROR );
}

RddFile *rddMemoFile( RddMemo *memo )
{
   return memo->file;
}

RddStatus rddMemoZap( RddMemo *memo )
{
   unsigned char header[ 4 ];

   store( header, 1 );
   if( ! rddSysFileWriteAt( memo->file, header, sizeof( header ), 0 ) || ! rddSysFileTrunc( memo->file, memo->blockSize ) || ! rddSysFileCommit( memo->file ) )
   {
      memo->poisoned = T;
      return RDD_WRITE_ERROR;
   }

   return RDD_OK;
}

RddStatus rddMemoSync( RddMemo *memo )
{
   if( memo->poisoned )
      return RDD_RECOVERY_REQUIRED;
   if( ! memo->readOnly && ! rddSysFileCommit( memo->file ) )
   {
      memo->poisoned = T;
      return RDD_WRITE_ERROR;
   }

   return RDD_OK;
}

/* ---------------------------------------------------------------------------------------------
   Values
   --------------------------------------------------------------------------------------------- */

RddStatus rddMemoRead( RddMemo *memo, const char *pointer, RddText *result )
{
   uint32_t  block;
   uint32_t  length = 0;
   int64_t   size;
   int64_t   offset;
   char     *data;
   RddStatus status = enter( memo, F );

   if( status != RDD_OK )
      return status;
   status = blockFromPointer( pointer, &block );
   size = rddSysFileSize( memo->file );
   offset = ( int64_t )block * memo->blockSize;
   if( status == RDD_OK && size < 0 )
      status = RDD_READ_ERROR;
   if( status == RDD_OK && block != 0 )
      status = storedLength( memo, size, offset, &length );
   if( status == RDD_OK && length > INT32_MAX )
      status = RDD_TEXT_OVERFLOW;
   data = malloc( IIF( status == RDD_OK, length, 0 ) + 1 );
   if( status == RDD_OK && length != 0 )
      status = readMemo( memo, data, length, offset + IIF( memo->standard, 0, 8 ) );
   status = leave( memo, status );
   if( status == RDD_OK )
   {
      data[ length ] = 0;
      result->data = data;
      result->length = length;
   }
   else
      free( data );

   return status;
}

RddStatus rddMemoWrite( RddMemo *memo, const char *data, size_t length, char *pointer )
{
   unsigned char header[ 8 ];
   unsigned char padding[ 64 ] = { 0 };
   uint32_t      oldBlock;
   uint32_t      oldLength;
   uint64_t      next = 0;
   uint64_t      blocks;
   uint64_t      end = 0;
   int64_t       size;
   int64_t       offset;
   xBool         reused = F;
   RddStatus     status;

   if( length > INT32_MAX )
      return RDD_TEXT_OVERFLOW;
   status = enter( memo, T );
   if( status != RDD_OK )
      return status;
   if( length == 0 )
   {
      status = leave( memo, RDD_OK );
      if( status == RDD_OK )
         encode( 0, pointer );

      return status;
   }
   size = rddSysFileSize( memo->file );
   if( size < 0 )
      status = RDD_READ_ERROR;
   else
      status = readMemo( memo, header, 4, 0 );
   if( status == RDD_OK )
   {
      next = MAX( get32( header ), ( ( uint64_t )size + memo->blockSize - 1 ) / memo->blockSize );
      blocks = blockCount( memo, length );
      if( ! memo->shared && blockFromPointer( pointer, &oldBlock ) == RDD_OK && oldBlock != 0 && storedLength( memo, size, ( int64_t )oldBlock * memo->blockSize, &oldLength ) == RDD_OK && blockCount( memo, oldLength ) >= blocks )
      {
         next = oldBlock;
         reused = T;
      }
      end = next + blocks;
      if( get32( header ) < 1 )
         status = RDD_CORRUPT_FILE;
      else if( end > UINT32_MAX )
         status = RDD_FIELD_OVERFLOW;
      else if( ! reused )
      {
         store( header, ( uint32_t )end );
         status = writeMemo( memo, header, 4, 0 );
      }
   }
   if( status == RDD_OK )
   {
      offset = ( int64_t )next * memo->blockSize;
      memcpy( header, IIF( memo->standard, "\x1A\x1A\x00\x00", "\xFF\xFF\x08\x00" ), 4 );
      store( header + 4, ( uint32_t )length + 8 );
      if( ! memo->standard )
      {
         status = writeMemo( memo, header, sizeof( header ), offset );
         offset += 8;
      }
      if( status == RDD_OK )
         status = writeMemo( memo, data, length, offset );
      offset += ( int64_t )length;
      if( status == RDD_OK && memo->standard )
      {
         status = writeMemo( memo, header, 2, offset );
         offset += 2;
      }
      while( status == RDD_OK && offset < ( int64_t )end * memo->blockSize )
      {
         size_t chunk = ( size_t )MIN( ( int64_t )end * memo->blockSize - offset, ( int64_t )sizeof( padding ) );

         status = writeMemo( memo, padding, chunk, offset );
         offset += ( int64_t )chunk;
      }
      memo->poisoned = status != RDD_OK;
   }
   status = leave( memo, status );
   if( status == RDD_OK )
      encode( ( uint32_t )next, pointer );

   return status;
}
