/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: customers.c
 *
 */

#include "xdev-rdd.h"

static const char *Name( void *data )
{
   ( void )data;
   return FieldGetC( 1 );
}

int main( void )
{
   static const DbField fields[] = { { "NAME", 'C', 30, 0 }, { "AMOUNT", 'N', 10, 2 } };

   DbCreate( "customers", fields, 2, NULL );
   DbUseArea( T, NULL, "customers", NULL, NIL, F );
   DbAppend( NIL );
   FieldPutC( 1, "Łukasz" );
   FieldPutN( 2, 12.5 );
   DbCreateIndex( "customers_name", "NAME", &( DbKey ){ .c = Name }, NIL );
   if( DbSeekC( "Łuk", NIL, F ) )
      FieldPutN( 2, 20 );
   DbCloseAll();

   return 0;
}
