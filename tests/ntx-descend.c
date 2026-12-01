/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: ntx-descend.c
 *
 */

// NTX in descending order: the DESCENDING option of an index and OrdDescend() which reverses an order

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

// The names of all records from the top as "c b ą a"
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
   static const char   *names[] = { "b", "a", "c", "ą" };
   DbKey                key = { .c = Name };
   OrdCondOpts          opts = { .descending = T };

   DbCreate( "descend", fields, 1, NULL );
   DbUseArea( T, NULL, "descend", NULL, F, F );
   for( int i = 0; i < 4; ++i )
   {
      DbAppend( NIL );
      FieldPutC( 1, names[ i ] );
   }

   OrdCondSet( &opts );
   DbCreateIndex( "descend", "NAME", &key, NIL );
   Check( "DESCENDING: c b ą a", strcmp( Walk(), "c b ą a" ) == 0 );
   Check( "OrdDescend() = .T.", OrdDescendN( 0, NULL, NIL ) );
   Check( "OrdKeyCount() = 4", OrdKeyCountN( 0, NULL ) == 4 );
   DbGoTop();
   Check( "OrdKeyNo() na górze = 1", OrdKeyNoN( 0, NULL ) == 1 );
   Check( "DbSeek( \"b\" ) i następny ą", DbSeekC( "b", F, F ) && ( DbSkip( 1 ), strncmp( FieldGetC( 1 ), "ą", 2 ) == 0 ) );

   OrdDescendN( 0, NULL, F );
   Check( "OrdDescend( .F. ): a ą b c", strcmp( Walk(), "a ą b c" ) == 0 );
   DbGoBottom();
   Check( "OrdKeyNo() na dole = 4", OrdKeyNoN( 0, NULL ) == 4 );

   DbCloseArea();
   DbUseArea( T, NULL, "descend", NULL, F, F );
   DbSetIndex( "descend", &key );
   Check( "po otwarciu znów malejący: c b ą a", strcmp( Walk(), "c b ą a" ) == 0 );

   OrdCondSet( NULL );
   DbCreateIndex( "ascend", "NAME", &key, NIL );
   Check( "rosnący: a ą b c", strcmp( Walk(), "a ą b c" ) == 0 );
   OrdScopeC( TOPSCOPE, "ą" );
   OrdScopeC( BOTTOMSCOPE, "b" );
   Check( "zakres ą..b: ą b", strcmp( Walk(), "ą b" ) == 0 );
   OrdDescendN( 0, NULL, T );
   Check( "zakres po OrdDescend( .T. ): b ą", strcmp( Walk(), "b ą" ) == 0 );
   Check( "OrdKeyCount() w zakresie = 2", OrdKeyCountN( 0, NULL ) == 2 );
   DbGoTop();
   Check( "OrdKeyNo() na górze zakresu = 1", OrdKeyNoN( 0, NULL ) == 1 );
   DbCloseAll();

   printf( "%s\n", failures == 0 ? "Wszystko OK" : "Są błędy" );

   return failures != 0;
}
