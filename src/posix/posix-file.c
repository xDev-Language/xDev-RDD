/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: posix-file.c
 *
 */

#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64

#include "../xdev-rdd-internal.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef F_OFD_SETLK
   #define LOCK_SET F_OFD_SETLK
#else
   #define LOCK_SET F_SETLK
#endif

#define SHARE_LOCK INT64_C( 0x7FFFFFFFFFFFFFFE )

struct RddFile
{
   int handle;
};

static int lastError;

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static int dosError( int error )
{
   switch( error )
   {
   case ENOENT: return 2;
   case ENOTDIR: return 3;
   case EMFILE: case ENFILE: return 4;
   case EACCES: case EPERM: case EROFS: return 5;
   case EAGAIN: return 32;
   case EEXIST: return 80;
   case ENOSPC: return 112;
   default: return 31;
   }
}

static xBool setLock( int handle, int type, int64_t offset, int64_t length )
{
   struct flock lock;

   memset( &lock, 0, sizeof( lock ) );
   lock.l_type = ( short )type;
   lock.l_whence = SEEK_SET;
   lock.l_start = ( off_t )offset;
   lock.l_len = ( off_t )length;

   return fcntl( handle, LOCK_SET, &lock ) == 0;
}

static RddFile *openedFile( int handle, xBool shared )
{
   RddFile *file;

   lastError = 0;
   if( handle < 0 )
   {
      lastError = dosError( errno );
      return NULL;
   }
   if( ! setLock( handle, IIF( shared, F_RDLCK, F_WRLCK ), SHARE_LOCK, 1 ) )
   {
      lastError = IIF( errno == EAGAIN || errno == EACCES, 32, dosError( errno ) );
      close( handle );
      return NULL;
   }
   file = malloc( sizeof( RddFile ) );
   file->handle = handle;

   return file;
}

/* ---------------------------------------------------------------------------------------------
   Files
   --------------------------------------------------------------------------------------------- */

RddFile *rddSysFileOpen( const char *path, xBool shared, xBool readOnly )
{
   int handle = open( path, O_RDWR | O_CLOEXEC );

   if( handle < 0 && readOnly )
      handle = open( path, O_RDONLY | O_CLOEXEC );

   return openedFile( handle, shared );
}

RddFile *rddSysFileCreate( const char *path )
{
   RddFile *file = openedFile( open( path, O_RDWR | O_CREAT | O_CLOEXEC, 0666 ), F );

   if( file != NULL && ftruncate( file->handle, 0 ) != 0 )
   {
      rddSysFileClose( file );
      return NULL;
   }

   return file;
}

xBool rddSysFileDelete( const char *path )
{
   return unlink( path ) == 0;
}

xBool rddSysFileExists( const char *path )
{
   struct stat info;

   return stat( path, &info ) == 0 && S_ISREG( info.st_mode );
}

int rddSysError( void )
{
   return lastError;
}

xBool rddSysFileClose( RddFile *file )
{
   xBool closed = close( file->handle ) == 0;

   free( file );

   return closed;
}

xBool rddSysFileReadAt( RddFile *file, void *buffer, size_t length, int64_t offset )
{
   char   *data = buffer;
   ssize_t done;

   while( length > 0 )
   {
      done = pread( file->handle, data, length, ( off_t )offset );
      if( done < 0 && errno == EINTR )
         continue;
      if( done <= 0 )
         return F;
      data += done;
      length -= ( size_t )done;
      offset += done;
   }

   return T;
}

xBool rddSysFileWriteAt( RddFile *file, const void *buffer, size_t length, int64_t offset )
{
   const char *data = buffer;
   ssize_t     done;

   while( length > 0 )
   {
      done = pwrite( file->handle, data, length, ( off_t )offset );
      if( done < 0 && errno == EINTR )
         continue;
      if( done <= 0 )
         return F;
      data += done;
      length -= ( size_t )done;
      offset += done;
   }

   return T;
}

int64_t rddSysFileSize( RddFile *file )
{
   struct stat status;

   if( fstat( file->handle, &status ) != 0 )
      return -1;

   return status.st_size;
}

xBool rddSysFileTrunc( RddFile *file, int64_t size )
{
   return ftruncate( file->handle, ( off_t )size ) == 0;
}

xBool rddSysFileCommit( RddFile *file )
{
   return fsync( file->handle ) == 0;
}

/* ---------------------------------------------------------------------------------------------
   Locks
   --------------------------------------------------------------------------------------------- */

xBool rddSysFileLock( RddFile *file, int64_t offset, int64_t length, xBool shared )
{
   return setLock( file->handle, IIF( shared, F_RDLCK, F_WRLCK ), offset, length );
}

xBool rddSysFileUnlock( RddFile *file, int64_t offset, int64_t length )
{
   return setLock( file->handle, F_UNLCK, offset, length );
}

void rddSysSleep( int milliseconds )
{
   struct timespec pause;

   pause.tv_sec = milliseconds / 1000;
   pause.tv_nsec = ( long )( milliseconds % 1000 ) * 1000000L;
   nanosleep( &pause, NULL );
}
