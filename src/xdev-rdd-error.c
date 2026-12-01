/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-error.c
 *
 */

#include "xdev-rdd-internal.h"

typedef struct
{
   int   genCode;
   int   subCode;
   xBool command;
} RddErrorCode;

static const RddErrorCode codes[] = { [ RDD_OK ] = { 0, 0, F },
                                      [ RDD_INVALID_ARGUMENT ] = { EG_ARG, 1015, T },
                                      [ RDD_INVALID_SCHEMA ] = { EG_ARG, 1014, T },
                                      [ RDD_DUPLICATE_NAME ] = { EG_ARG, 1014, T },
                                      [ RDD_INVALID_TEXT ] = { EG_DATATYPE, 1020, F },
                                      [ RDD_TEXT_OVERFLOW ] = { EG_DATAWIDTH, 1021, F },
                                      [ RDD_AREA_NOT_FOUND ] = { EG_NOTABLE, 2001, T },
                                      [ RDD_AREA_IN_USE ] = { EG_LIMIT, 1027, T },
                                      [ RDD_FIELD_TYPE ] = { EG_DATATYPE, 1020, F },
                                      [ RDD_READ_ONLY ] = { EG_READONLY, 1025, F },
                                      [ RDD_NO_RECORD ] = { EG_ARG, 1015, T },
                                      [ RDD_INVALID_RECORD ] = { EG_CORRUPTION, 1012, F },
                                      [ RDD_UNSUPPORTED_FORMAT ] = { EG_CORRUPTION, 1012, F },
                                      [ RDD_CORRUPT_FILE ] = { EG_CORRUPTION, 1012, F },
                                      [ RDD_OPEN_ERROR ] = { EG_OPEN, 1001, F },
                                      [ RDD_CREATE_ERROR ] = { EG_CREATE, 1004, F },
                                      [ RDD_READ_ERROR ] = { EG_READ, 1010, F },
                                      [ RDD_WRITE_ERROR ] = { EG_WRITE, 1011, F },
                                      [ RDD_CLOSE_ERROR ] = { EG_CLOSE, 1011, F },
                                      [ RDD_LOCK_FAILED ] = { EG_LOCK, 1038, F },
                                      [ RDD_RECORD_UNLOCKED ] = { EG_UNLOCKED, 1022, F },
                                      [ RDD_FIELD_OVERFLOW ] = { EG_DATAWIDTH, 1021, F },
                                      [ RDD_INVALID_FIELD_VALUE ] = { EG_DATATYPE, 1020, F },
                                      [ RDD_RECOVERY_REQUIRED ] = { EG_CORRUPTION, 1012, F },
                                      [ RDD_SHARED_OPERATION ] = { EG_SHARED, 1023, F },
                                      [ RDD_NO_ORDER ] = { EG_NOORDER, 1201, F },
                                      [ RDD_CYCLIC_RELATION ] = { EG_ARG, 1004, T },
                                      [ RDD_UNSUPPORTED ] = { EG_UNSUPPORTED, 1000, F },
                                      [ RDD_NO_ALIAS ] = { EG_NOALIAS, 1002, T },
                                      [ RDD_DUPLICATE_ALIAS ] = { EG_DUPALIAS, 1011, T },
                                      [ RDD_BAD_ALIAS ] = { EG_BADALIAS, 1010, T },
                                      [ RDD_NO_DRIVER ] = { EG_ARG, 1015, T },
                                      [ RDD_APPEND_LOCK ] = { EG_APPENDLOCK, 1024, F } };

static const char *const descriptions[] = { [ 0 ] = "",
                                            [ EG_ARG ] = "Argument error",
                                            [ EG_BOUND ] = "Bound error",
                                            [ EG_NOALIAS ] = "Alias does not exist",
                                            [ EG_BADALIAS ] = "Illegal characters in alias",
                                            [ EG_DUPALIAS ] = "Alias already in use",
                                            [ EG_CREATE ] = "Create error",
                                            [ EG_OPEN ] = "Open error",
                                            [ EG_CLOSE ] = "Close error",
                                            [ EG_READ ] = "Read error",
                                            [ EG_WRITE ] = "Write error",
                                            [ EG_UNSUPPORTED ] = "Operation not supported",
                                            [ EG_LIMIT ] = "Limit exceeded",
                                            [ EG_CORRUPTION ] = "Corruption detected",
                                            [ EG_DATATYPE ] = "Data type error",
                                            [ EG_DATAWIDTH ] = "Data width error",
                                            [ EG_NOTABLE ] = "Workarea not in use",
                                            [ EG_NOORDER ] = "Workarea not indexed",
                                            [ EG_SHARED ] = "Exclusive required",
                                            [ EG_UNLOCKED ] = "Lock required",
                                            [ EG_READONLY ] = "Write not allowed",
                                            [ EG_APPENDLOCK ] = "Append lock failed",
                                            [ EG_LOCK ] = "Lock Failure" };

static xBool defaultHandler( Error *error );

static ErrorHandler handler = defaultHandler;

/* ---------------------------------------------------------------------------------------------
   Default handler
   --------------------------------------------------------------------------------------------- */

static xBool defaultHandler( Error *error )
{
   if( error->genCode == EG_OPEN && error->osCode == RDD_SHARING_VIOLATION && error->canDefault )
   {
      NetErr( T );
      return F;
   }
   if( error->genCode == EG_APPENDLOCK && error->canDefault )
   {
      NetErr( T );
      return F;
   }
   fprintf( stderr, "\n%s %s/%d  %s", IIF( error->severity > ES_WARNING, "Error", "Warning" ), error->subSystem, error->subCode, error->description );
   if( *error->filename != 0 )
      fprintf( stderr, ": %s", error->filename );
   else if( *error->operation != 0 )
      fprintf( stderr, ": %s", error->operation );
   if( error->osCode != 0 )
      fprintf( stderr, " (DOS Error %d) ", error->osCode );
   fputc( '\n', stderr );
   exit( 1 );
}

/* ---------------------------------------------------------------------------------------------
   Errors
   --------------------------------------------------------------------------------------------- */

ErrorHandler ErrorBlock( ErrorHandler newHandler )
{
   ErrorHandler previous = handler;

   if( newHandler != NULL )
      handler = newHandler;

   return previous;
}

xBool rddRaise( RddStatus status, const char *subSystem, int subCode, const char *operation, const char *filename, int osCode, xBool canRetry, int tries )
{
   Error error;

   memset( &error, 0, sizeof( error ) );
   error.genCode = codes[ status ].genCode;
   error.subCode = IIF( subCode != 0, subCode, codes[ status ].subCode );
   error.subSystem = IIF( codes[ status ].command, "DBCMD", subSystem );
   error.description = descriptions[ error.genCode ];
   error.operation = IIF( operation != NULL, operation, "" );
   error.filename = IIF( filename != NULL, filename, "" );
   error.osCode = osCode;
   error.severity = ES_ERROR;
   error.tries = tries;
   error.canDefault = T;
   error.canRetry = canRetry;

   return handler( &error ) && canRetry;
}
