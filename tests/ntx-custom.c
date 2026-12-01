/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: ntx-custom.c
 *
 */

// NTX: a CUSTOM order filled by OrdKeyAdd() and OrdKeyDel(), and an order built with USECURRENT

#include "xdev-rdd.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static const char *Name( void *data )
{
   ( void )data;
   return FieldGetC( 1 );
}

static void Check( const char *name, int passed )
{
   printf( "%-44s %s\n", name, passed ? "OK" : "BŁĄD" );
   failures += ! passed;
}

// The names of all records from the top as "a b c"
static const char *Walk( void )
{
   static char text[ 64 ];
   char        name[ 16 ];

   text[ 0 ] = 0;
   for( DbGoTop(); ! Eof(); DbSkip( 1 ) )
   {
      sscanf( FieldGetC( 1 ), "%15s", name );
      strcat( text, IIF( text[ 0 ] != 0, " ", "" ) );
      strcat( text, name );
   }

   return text;
}

int main( void )
{
   static const DbField fields[] = { { "NAME", 'C', 10, 0 } };
   static const char   *names[] = { "e", "b", "d", "a", "c" };
   DbKey                key = { .c = Name };
   OrdCondOpts          custom = { .custom = T };
   OrdCondOpts          current = { .useCurrent = T };

   DbCreate( "custom", fields, 1, NULL );
   DbUseArea( T, NULL, "custom", NULL, F, F );
   for( int i = 0; i < 5; ++i )
   {
      DbAppend( NIL );
      FieldPutC( 1, names[ i ] );
   }

   OrdCondSet( &custom );
   DbCreateIndex( "custom", "NAME", &key, NIL );
   Check( "CUSTOM: pusty po utworzeniu", OrdKeyCountC( "custom", NULL ) == 0 );

   DbSetOrder( 0 );
   DbGoto( 2 );
   Check( "OrdKeyAdd() rekordu 2 (b)", OrdKeyAddC( "custom", NULL ) );
   DbGoto( 4 );
   Check( "OrdKeyAdd() rekordu 4 (a)", OrdKeyAddC( "custom", NULL ) );
   Check( "drugi OrdKeyAdd() tego samego = .F.", ! OrdKeyAddC( "custom", NULL ) );
   OrdSetFocusC( "custom", NULL );
   Check( "kolejność: a b", strcmp( Walk(), "a b" ) == 0 );

   DbAppend( NIL );
   FieldPutC( 1, "f" );
   DbCommit();
   Check( "nowy rekord nie trafia do CUSTOM", OrdKeyCountC( "custom", NULL ) == 2 );

   DbGoto( 4 );
   Check( "OrdKeyDel() rekordu 4 (a)", OrdKeyDelC( "custom", NULL ) );
   Check( "drugi OrdKeyDel() = .F.", ! OrdKeyDelC( "custom", NULL ) );
   Check( "kolejność: b", strcmp( Walk(), "b" ) == 0 );

   DbCloseArea();
   DbUseArea( T, NULL, "custom", NULL, F, F );
   DbSetIndex( "custom", &key );
   DbGoto( 5 );
   Check( "po otwarciu nadal CUSTOM: OrdKeyAdd() (c)", OrdKeyAddC( "custom", NULL ) );
   Check( "kolejność: b c", strcmp( Walk(), "b c" ) == 0 );

   OrdCondSet( NULL );
   DbCreateIndex( "byname", "NAME", &key, NIL );
   OrdScopeC( TOPSCOPE, "b" );
   OrdScopeC( BOTTOMSCOPE, "d" );
   OrdCondSet( &current );
   DbCreateIndex( "subset", "NAME", &key, NIL );
   Check( "USECURRENT w zakresie b..d: 3 klucze", OrdKeyCountC( "subset", NULL ) == 3 );
   Check( "USECURRENT: b c d", strcmp( Walk(), "b c d" ) == 0 );
   DbCloseAll();

   printf( "%s\n", failures == 0 ? "Wszystko OK" : "Są błędy" );

   return failures != 0;
}
