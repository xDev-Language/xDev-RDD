/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: win32-file.c
 *
 */

#include "../xdev-rdd-internal.h"

#include <windows.h>

struct RddFile
{
   HANDLE handle;
};

static int lastError;

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static wchar_t *widePath( const char *path )
{
   int      length = MultiByteToWideChar( CP_UTF8, 0, path, -1, NULL, 0 );
   wchar_t *wide = malloc( length * sizeof( wchar_t ) );

   MultiByteToWideChar( CP_UTF8, 0, path, -1, wide, length );

   return wide;
}

static RddFile *openFile( const char *path, DWORD access, DWORD share, DWORD disposition )
{
   wchar_t *wide = widePath( path );
   RddFile *file = NULL;
   HANDLE   handle;
   DWORD    error;

   handle = CreateFileW( wide, access, share, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL );
   error = GetLastError();
   free( wide );

   lastError = IIF( handle == INVALID_HANDLE_VALUE, ( int )error, 0 );
   if( handle != INVALID_HANDLE_VALUE )
   {
      file = malloc( sizeof( RddFile ) );
      file->handle = handle;
   }

   return file;
}

static OVERLAPPED overlappedAt( int64_t offset )
{
   OVERLAPPED overlapped = { 0 };

   overlapped.Offset = ( DWORD )offset;
   overlapped.OffsetHigh = ( DWORD )( ( uint64_t )offset >> 32 );

   return overlapped;
}

/* ---------------------------------------------------------------------------------------------
   Files
   --------------------------------------------------------------------------------------------- */

RddFile *rddSysFileOpen( const char *path, xBool shared, xBool readOnly )
{
   DWORD access = GENERIC_READ | IIF( readOnly, 0, GENERIC_WRITE );
   DWORD share = IIF( shared, FILE_SHARE_READ | FILE_SHARE_WRITE, 0 );

   return openFile( path, access, share, OPEN_EXISTING );
}

RddFile *rddSysFileCreate( const char *path )
{
   return openFile( path, GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS );
}

xBool rddSysFileDelete( const char *path )
{
   wchar_t *wide = widePath( path );
   xBool    deleted = DeleteFileW( wide ) != 0;

   free( wide );

   return deleted;
}

xBool rddSysFileExists( const char *path )
{
   wchar_t *wide = widePath( path );
   DWORD    attributes = GetFileAttributesW( wide );

   free( wide );

   return attributes != INVALID_FILE_ATTRIBUTES && ( attributes & FILE_ATTRIBUTE_DIRECTORY ) == 0;
}

int rddSysError( void )
{
   return lastError;
}

xBool rddSysFileClose( RddFile *file )
{
   xBool closed = CloseHandle( file->handle ) != 0;

   free( file );

   return closed;
}

xBool rddSysFileReadAt( RddFile *file, void *buffer, size_t length, int64_t offset )
{
   char *data = buffer;

   while( length > 0 )
   {
      OVERLAPPED overlapped = overlappedAt( offset );
      DWORD      chunk = ( DWORD )MIN( length, ( size_t )0x40000000 );
      DWORD      done = 0;

      if( ! ReadFile( file->handle, data, chunk, &done, &overlapped ) || done == 0 )
         return F;
      data += done;
      length -= done;
      offset += done;
   }

   return T;
}

xBool rddSysFileWriteAt( RddFile *file, const void *buffer, size_t length, int64_t offset )
{
   const char *data = buffer;

   while( length > 0 )
   {
      OVERLAPPED overlapped = overlappedAt( offset );
      DWORD      chunk = ( DWORD )MIN( length, ( size_t )0x40000000 );
      DWORD      done = 0;

      if( ! WriteFile( file->handle, data, chunk, &done, &overlapped ) || done == 0 )
         return F;
      data += done;
      length -= done;
      offset += done;
   }

   return T;
}

int64_t rddSysFileSize( RddFile *file )
{
   LARGE_INTEGER size;

   if( ! GetFileSizeEx( file->handle, &size ) )
      return -1;

   return size.QuadPart;
}

xBool rddSysFileTrunc( RddFile *file, int64_t size )
{
   LARGE_INTEGER position;

   position.QuadPart = size;

   return SetFilePointerEx( file->handle, position, NULL, FILE_BEGIN ) && SetEndOfFile( file->handle );
}

xBool rddSysFileCommit( RddFile *file )
{
   return FlushFileBuffers( file->handle ) != 0;
}

/* ---------------------------------------------------------------------------------------------
   Locks
   --------------------------------------------------------------------------------------------- */

xBool rddSysFileLock( RddFile *file, int64_t offset, int64_t length, xBool shared )
{
   OVERLAPPED overlapped = overlappedAt( offset );
   DWORD      flags = LOCKFILE_FAIL_IMMEDIATELY | IIF( shared, 0, LOCKFILE_EXCLUSIVE_LOCK );

   return LockFileEx( file->handle, flags, 0, ( DWORD )length, ( DWORD )( ( uint64_t )length >> 32 ), &overlapped ) != 0;
}

xBool rddSysFileUnlock( RddFile *file, int64_t offset, int64_t length )
{
   OVERLAPPED overlapped = overlappedAt( offset );

   return UnlockFileEx( file->handle, 0, ( DWORD )length, ( DWORD )( ( uint64_t )length >> 32 ), &overlapped ) != 0;
}

void rddSysSleep( int milliseconds )
{
   Sleep( ( DWORD )milliseconds );
}
