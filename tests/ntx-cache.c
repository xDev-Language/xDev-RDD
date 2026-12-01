/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: ntx-cache.c
 *
 */

// NTX pages in memory: an order of many pages stays right after many changes, and a change made in one
// work area is seen by another work area sharing the same index

#include "xdev-rdd.h"

#include <stdio.h>

enum
{
   RECORDS = 3000
};

static int failures = 0;

static double Number( void *data )
{
   ( void )data;
   return FieldGetN( 1 );
}

static void Check( const char *name, int passed )
{
   printf( "%-44s %s\n", name, passed ? "OK" : "BŁĄD" );
   failures += ! passed;
}

// The keys from the top are in order and their number is count
static int Sorted( int count )
{
   double previous = -1e300;
   int    seen = 0;

   for( DbGoTop(); ! Eof(); DbSkip( 1 ) )
   {
      if( FieldGetN( 1 ) < previous )
         return 0;
      previous = FieldGetN( 1 );
      ++seen;
   }

   return seen == count;
}

int main( void )
{
   static const DbField fields[] = { { "NUMBER", 'N', 8, 0 } };
   DbKey                key = { .n = Number, .length = 8 };
   int                  found = 0;

   DbCreate( "cache", fields, 1, NULL );
   DbUseArea( T, NULL, "cache", NULL, F, F );
   for( int i = 1; i <= RECORDS; ++i )
   {
      DbAppend( NIL );
      FieldPutN( 1, ( i * 7919 ) % RECORDS );
   }
   DbCreateIndex( "cache", "NUMBER", &key, NIL );
   Check( "3000 kluczy po kolei", Sorted( RECORDS ) );

   for( int i = 0; i < RECORDS; i += 50 )
      found += DbSeekN( i, F, F );
   Check( "DbSeek() co 50: 60 trafień", found == 60 );

   for( int i = 1; i <= RECORDS; i += 3 )
   {
      DbGoto( i );
      FieldPutN( 1, FieldGetN( 1 ) + 100000 );
   }
   DbCommit();
   Check( "po 1000 zmianach klucze po kolei", Sorted( RECORDS ) );
   DbGoBottom();
   Check( "ostatni klucz > 100000", FieldGetN( 1 ) > 100000 );
   DbCloseAll();

   DbUseArea( T, NULL, "cache", "first", T, F );
   DbSetIndex( "cache", &key );
   DbUseArea( T, NULL, "cache", "second", T, F );
   DbSetIndex( "cache", &key );
   DbGoTop();
   Check( "drugi obszar: pierwszy klucz 0", FieldGetN( 1 ) == 0 );

   DbSelectAreaC( "first" );
   DbGoto( 1 );
   RLock();
   FieldPutN( 1, -5 );
   DbCommit();
   DbUnlock();

   DbSelectAreaC( "second" );
   DbGoTop();
   Check( "drugi obszar widzi zmianę: -5", FieldGetN( 1 ) == -5 && RecNo() == 1 );
   Check( "drugi obszar: 3000 kluczy po kolei", Sorted( RECORDS ) );
   DbCloseAll();

   printf( "%s\n", failures == 0 ? "Wszystko OK" : "Są błędy" );

   return failures != 0;
}
