/*
 * Copyright (c) 2024-2026 xDev-Language
 *
 * Library...: xDev-RDD
 * File......: xdev-rdd-ntx.c
 *
 */

#include "xdev-rdd-internal.h"

enum
{
   NTX_PAGE = 1024,
   NTX_KEY = 256,
   NTX_DEPTH = 64,
   NTX_KEYS = 90,
   NTX_CACHE = 32,
   NTX_FOR = 0x0001,
   NTX_OLD = 0x0003,
   NTX_DEFAULT = 0x0006,
   NTX_CUSTOM = 0x0020,
   NTX_SORT = 0x0100,
   NTX_LARGE = 0x0200
};

#define NTX_LOCK( index )        ( index )->area->driver->indexLock
#define NTX_LOCK_LENGTH( index ) ( index )->area->driver->indexLockLength

typedef struct
{
   uint32_t      record;
   unsigned char value[ NTX_KEY ];
} NtxKey;

typedef struct
{
   NtxKey       key;
   uint32_t     path[ NTX_DEPTH ];
   unsigned int slots[ NTX_DEPTH ];
   unsigned int depth;
   xBool        valid;
} NtxCursor;

typedef struct
{
   NtxKey       keys[ NTX_KEYS + 1 ];
   uint32_t     children[ NTX_KEYS + 2 ];
   unsigned int count;
} NtxNode;

// A page kept in memory; a dirty page goes to the file before the header at the end of the change
typedef struct NtxPage
{
   struct NtxPage *next;
   uint32_t        number;
   uint64_t        used;
   xBool           dirty;
   unsigned char   bytes[ NTX_PAGE ];
} NtxPage;

struct RddIndex
{
   RddIndex      *next;
   RddArea       *area;
   RddFile       *file;
   NtxPage       *cache;
   size_t         cached;
   uint64_t       clock;
   uint16_t       cacheVersion;
   DbKey          key;
   char           type;
   DbFor          forCondition;
   void          *forData;
   char          *bag;
   unsigned char *memory;
   uint32_t       capacity;
   char           expression[ RDD_MAX_EXPRESSION + 1 ];
   char           forExpression[ RDD_MAX_EXPRESSION + 1 ];
   char           name[ 11 ];
   unsigned int   length;
   unsigned int   decimals;
   unsigned int   maximum;
   xBool          unique;
   xBool          descending;
   xBool          reversed;
   xBool          custom;
   xBool          shared;
   xBool          largeFile;
   xBool          sortRecNo;
   xBool          tagged;
   xBool          changed;
   xBool          included;
   xBool          inserted;
   uint16_t       version;
   uint32_t       root;
   uint32_t       freePage;
   uint32_t       pages;
   NtxKey         oldKey;
   NtxKey         newKey;
   NtxKey         scopes[ 2 ];
   size_t         scopeLengths[ 2 ];
   xBool          scoped[ 2 ];
   uint64_t       count;
   uint16_t       countVersion;
   xBool          counted;
};

typedef struct
{
   const NtxKey *key;
   size_t        length;
   xBool         records;
} NtxBound;

/* ---------------------------------------------------------------------------------------------
   Helper functions
   --------------------------------------------------------------------------------------------- */

static uint16_t get16( const unsigned char *data )
{
   return ( uint16_t )( data[ 0 ] | data[ 1 ] << 8 );
}

static uint32_t get32( const unsigned char *data )
{
   return data[ 0 ] | ( uint32_t )data[ 1 ] << 8 | ( uint32_t )data[ 2 ] << 16 | ( uint32_t )data[ 3 ] << 24;
}

static void put16( unsigned char *data, unsigned int value )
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

static uint32_t nextChar( const unsigned char *text, size_t *position, size_t limit )
{
   uint32_t code = text[ *position ];
   int      more = 0;

   ++*position;
   if( code >= 0xF0 )
      more = 3;
   else if( code >= 0xE0 )
      more = 2;
   else if( code >= 0xC0 )
      more = 1;
   code &= ( uint32_t )IIF( more == 3, 0x07, IIF( more == 2, 0x0F, IIF( more == 1, 0x1F, 0xFF ) ) );
   while( more > 0 && *position < limit && ( text[ *position ] & 0xC0 ) == 0x80 )
   {
      code = code << 6 | ( text[ *position ] & 0x3F );
      ++*position;
      --more;
   }

   return code;
}

static uint32_t weightOf( uint32_t code )
{
   return IIF( code < 0x10000, rddCollation[ code ], 0x10000 + code );
}

static int collate( const unsigned char *left, const unsigned char *right, size_t length, size_t limit )
{
   size_t   leftPosition = 0;
   size_t   rightPosition = 0;
   uint32_t leftWeight;
   uint32_t rightWeight;

   while( leftPosition < length && rightPosition < length )
   {
      leftWeight = weightOf( nextChar( left, &leftPosition, limit ) );
      rightWeight = weightOf( nextChar( right, &rightPosition, limit ) );
      if( leftWeight != rightWeight )
         return IIF( leftWeight < rightWeight, -1, 1 );
   }

   return 0;
}

static int compare( const RddIndex *index, const NtxKey *left, const NtxKey *right, size_t length, xBool records )
{
   int order = IIF( index->type == 'C', collate( left->value, right->value, length, index->length ), memcmp( left->value, right->value, length ) );

   if( index->descending )
      order = -order;
   if( order == 0 && records )
      order = ( left->record > right->record ) - ( left->record < right->record );

   return order;
}

static void recordKey( RddIndex *index, char *record, uint64_t recNo, NtxKey *key )
{
   RddValue value;

   rddKeyValue( index->area, &index->key, record, recNo, &value );
   rddKeyEncode( &value, index->length, index->decimals, ( char * )key->value );
   key->record = ( uint32_t )recNo;
}

static xBool recordIncluded( RddIndex *index, char *record, uint64_t recNo )
{
   return index->forCondition == NULL || rddRecordCondition( index->area, index->forCondition, index->forData, record, recNo );
}

static const char *baseOf( const char *path )
{
   const char *base = path;

   for( ; *path != 0; ++path )
   {
      if( *path == '/' || *path == '\\' || *path == ':' )
         base = path + 1;
   }

   return base;
}

static char *bagName( const char *path )
{
   const char *base = baseOf( path );
   const char *dot = strrchr( base, '.' );
   size_t      length = IIF( dot != NULL, ( size_t )( dot - base ), strlen( base ) );
   char       *bag = malloc( length + 1 );

   memcpy( bag, base, length );
   bag[ length ] = 0;

   return bag;
}

/* ---------------------------------------------------------------------------------------------
   Pages
   --------------------------------------------------------------------------------------------- */

static void cacheDrop( RddIndex *index )
{
   NtxPage *page;

   while( index->cache != NULL )
   {
      page = index->cache;
      index->cache = page->next;
      free( page );
   }
   index->cached = 0;
}

static NtxPage *cacheFind( RddIndex *index, uint32_t number )
{
   NtxPage *page;

   for( page = index->cache; page != NULL; page = page->next )
   {
      if( page->number == number )
      {
         page->used = ++index->clock;
         return page;
      }
   }

   return NULL;
}

// A new page in memory; the least used clean page leaves when the memory is full
static NtxPage *cacheAdd( RddIndex *index, uint32_t number )
{
   NtxPage **position;
   NtxPage **oldest = NULL;
   NtxPage  *page;

   if( index->cached >= NTX_CACHE )
   {
      for( position = &index->cache; *position != NULL; position = &( *position )->next )
      {
         if( ! ( *position )->dirty && ( oldest == NULL || ( *position )->used < ( *oldest )->used ) )
            oldest = position;
      }
      if( oldest != NULL )
      {
         page = *oldest;
         *oldest = page->next;
         free( page );
         --index->cached;
      }
   }
   page = malloc( sizeof( NtxPage ) );
   page->number = number;
   page->used = ++index->clock;
   page->dirty = F;
   page->next = index->cache;
   index->cache = page;
   ++index->cached;

   return page;
}

// The dirty pages to the file; on an error the memory is dropped and the file keeps the last header
static RddStatus cacheFlush( RddIndex *index )
{
   NtxPage  *page;
   RddStatus status = RDD_OK;

   for( page = index->cache; page != NULL && status == RDD_OK; page = page->next )
   {
      if( page->dirty && ! rddSysFileWriteAt( index->file, page->bytes, NTX_PAGE, ( int64_t )page->number * NTX_PAGE ) )
         status = RDD_WRITE_ERROR;
      page->dirty = F;
   }
   if( status != RDD_OK )
      cacheDrop( index );

   return status;
}

static RddStatus readPage( RddIndex *index, uint32_t number, unsigned char *bytes )
{
   NtxPage *page;

   if( number == 0 || number >= index->pages )
      return RDD_CORRUPT_FILE;
   if( index->memory != NULL )
   {
      memcpy( bytes, index->memory + ( size_t )number * NTX_PAGE, NTX_PAGE );
      return RDD_OK;
   }
   page = cacheFind( index, number );
   if( page == NULL )
   {
      page = cacheAdd( index, number );
      if( ! rddSysFileReadAt( index->file, page->bytes, NTX_PAGE, ( int64_t )number * NTX_PAGE ) )
      {
         index->cache = page->next;
         --index->cached;
         free( page );
         return RDD_READ_ERROR;
      }
   }
   memcpy( bytes, page->bytes, NTX_PAGE );

   return RDD_OK;
}

static RddStatus writePage( RddIndex *index, uint32_t number, const unsigned char *bytes )
{
   NtxPage *page;

   if( index->memory != NULL )
   {
      memcpy( index->memory + ( size_t )number * NTX_PAGE, bytes, NTX_PAGE );
      return RDD_OK;
   }
   page = cacheFind( index, number );
   if( page == NULL )
      page = cacheAdd( index, number );
   memcpy( page->bytes, bytes, NTX_PAGE );
   page->dirty = T;

   return RDD_OK;
}

static uint32_t filePointer( const RddIndex *index, uint32_t page )
{
   return IIF( index->largeFile, page, page * NTX_PAGE );
}

static xBool pageNumber( const RddIndex *index, uint32_t pointer, uint32_t *page )
{
   *page = IIF( index->largeFile, pointer, pointer / NTX_PAGE );

   return ( index->largeFile || pointer % NTX_PAGE == 0 ) && *page < index->pages;
}

static RddStatus load( RddIndex *index, uint32_t number, NtxNode *node )
{
   unsigned char bytes[ NTX_PAGE ];
   unsigned int  base = ( index->maximum + 2 ) * 2;
   unsigned int  slot;
   unsigned int  offset;
   RddStatus     status = readPage( index, number, bytes );

   if( status != RDD_OK )
      return status;
   node->count = get16( bytes );
   if( node->count > index->maximum )
      return RDD_CORRUPT_FILE;
   for( slot = 0; slot <= node->count; ++slot )
   {
      offset = get16( bytes + 2 + slot * 2 );
      if( offset < base || offset > NTX_PAGE - index->length - 8 )
         return RDD_CORRUPT_FILE;
      if( ! pageNumber( index, get32( bytes + offset ), &node->children[ slot ] ) )
         return RDD_CORRUPT_FILE;
      if( slot < node->count )
      {
         node->keys[ slot ].record = get32( bytes + offset + 4 );
         memcpy( node->keys[ slot ].value, bytes + offset + 8, index->length );
      }
   }

   return RDD_OK;
}

static RddStatus save( RddIndex *index, uint32_t number, const NtxNode *node )
{
   unsigned char bytes[ NTX_PAGE ] = { 0 };
   unsigned int  slot;
   unsigned int  offset;

   put16( bytes, node->count );
   for( slot = 0; slot <= index->maximum; ++slot )
   {
      offset = ( index->maximum + 2 ) * 2 + slot * ( index->length + 8 );
      put16( bytes + 2 + slot * 2, offset );
      if( slot <= node->count )
         put32( bytes + offset, filePointer( index, node->children[ slot ] ) );
      if( slot < node->count )
      {
         put32( bytes + offset + 4, node->keys[ slot ].record );
         memcpy( bytes + offset + 8, node->keys[ slot ].value, index->length );
      }
   }

   return writePage( index, number, bytes );
}

static RddStatus release( RddIndex *index, uint32_t number )
{
   NtxNode  *node = calloc( 1, sizeof( NtxNode ) );
   RddStatus status;

   node->children[ 0 ] = index->freePage;
   index->freePage = number;
   status = save( index, number, node );
   free( node );

   return status;
}

static RddStatus allocate( RddIndex *index, uint32_t *number )
{
   unsigned char bytes[ NTX_PAGE ];
   unsigned int  offset;
   uint32_t      next;
   RddStatus     status = RDD_OK;

   if( index->freePage != 0 )
   {
      status = readPage( index, index->freePage, bytes );
      offset = IIF( status == RDD_OK, get16( bytes + 2 ), 0 );
      if( status == RDD_OK && ( offset < 4 || offset > NTX_PAGE - 4 || ! pageNumber( index, get32( bytes + offset ), &next ) || next == index->freePage ) )
         status = RDD_CORRUPT_FILE;
      if( status == RDD_OK )
      {
         *number = index->freePage;
         index->freePage = next;
      }

      return status;
   }
   if( index->pages >= UINT32_MAX / NTX_PAGE )
      return RDD_FIELD_OVERFLOW;
   *number = index->pages++;
   if( index->memory != NULL && index->pages > index->capacity )
   {
      index->capacity *= 2;
      index->memory = realloc( index->memory, ( size_t )index->capacity * NTX_PAGE );
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Header and lock
   --------------------------------------------------------------------------------------------- */

static RddStatus readHeader( RddIndex *index, xBool opening )
{
   unsigned char bytes[ NTX_PAGE ];
   int64_t       size = rddSysFileSize( index->file );
   unsigned int  flags;
   size_t        i;

   if( size < 0 || ! rddSysFileReadAt( index->file, bytes, NTX_PAGE, 0 ) )
      return RDD_READ_ERROR;
   flags = get16( bytes );
   if( size < 2 * NTX_PAGE || size % NTX_PAGE != 0 )
      return RDD_CORRUPT_FILE;
   if( ( flags & ~( unsigned int )( NTX_FOR | NTX_DEFAULT | NTX_CUSTOM | NTX_SORT | NTX_LARGE ) ) != 0 || ( ( flags & NTX_DEFAULT ) != NTX_DEFAULT && flags != NTX_OLD ) || get16( bytes + 280 ) > 1 )
      return RDD_UNSUPPORTED_FORMAT;
   if( opening )
   {
      index->length = get16( bytes + 14 );
      index->maximum = get16( bytes + 18 );
      if( index->length == 0 || index->length > NTX_KEY || index->maximum < 2 || index->maximum > NTX_KEYS || ( index->maximum + 2 ) * 2 + ( index->maximum + 1 ) * ( index->length + 8 ) > NTX_PAGE )
         return RDD_CORRUPT_FILE;
      index->decimals = get16( bytes + 16 );
      index->unique = bytes[ 278 ] != 0;
      index->descending = bytes[ 280 ] != 0;
      index->custom = ( flags & NTX_CUSTOM ) != 0;
      index->largeFile = ( flags & NTX_LARGE ) != 0;
      index->sortRecNo = ( flags & NTX_SORT ) != 0;
      memcpy( index->expression, bytes + 22, RDD_MAX_EXPRESSION );
      if( ( flags & NTX_FOR ) != 0 && bytes[ 282 ] >= 0x20 )
         memcpy( index->forExpression, bytes + 282, RDD_MAX_EXPRESSION );
      index->tagged = bytes[ 538 ] >= 0x20;
      for( i = 0; i < 10 && IIF( index->tagged, bytes[ 538 + i ] >= 0x20, index->bag[ i ] != 0 ); ++i )
         index->name[ i ] = ( char )IIF( index->tagged, bytes[ 538 + i ], IIF( index->bag[ i ] >= 'a' && index->bag[ i ] <= 'z', index->bag[ i ] - 'a' + 'A', index->bag[ i ] ) );
   }
   if( get16( bytes + 14 ) != index->length || get16( bytes + 18 ) != index->maximum || ( bytes[ 280 ] != 0 ) != index->descending )
      return RDD_CORRUPT_FILE;
   index->version = get16( bytes + 2 );
   index->pages = ( uint32_t )( size / NTX_PAGE );
   if( ! pageNumber( index, get32( bytes + 4 ), &index->root ) || ! pageNumber( index, get32( bytes + 8 ), &index->freePage ) || index->root == 0 )
      return RDD_CORRUPT_FILE;

   return RDD_OK;
}

static RddStatus writeHeader( RddIndex *index )
{
   unsigned char bytes[ NTX_PAGE ] = { 0 };
   RddStatus     status;
   unsigned int  flags = NTX_DEFAULT | IIF( index->forExpression[ 0 ] != 0, NTX_FOR, 0 ) | IIF( index->custom, NTX_CUSTOM, 0 ) | IIF( index->sortRecNo, NTX_SORT, 0 ) | IIF( index->largeFile, NTX_LARGE, 0 );

   put16( bytes, flags );
   put16( bytes + 2, ++index->version );
   put32( bytes + 4, filePointer( index, index->root ) );
   put32( bytes + 8, filePointer( index, index->freePage ) );
   put16( bytes + 12, index->length + 8 );
   put16( bytes + 14, index->length );
   put16( bytes + 16, index->decimals );
   put16( bytes + 18, index->maximum );
   put16( bytes + 20, index->maximum / 2 );
   memcpy( bytes + 22, index->expression, strlen( index->expression ) );
   bytes[ 278 ] = ( unsigned char )index->unique;
   bytes[ 280 ] = ( unsigned char )index->descending;
   memcpy( bytes + 282, index->forExpression, strlen( index->forExpression ) );
   if( index->tagged )
      memcpy( bytes + 538, index->name, strlen( index->name ) );
   bytes[ 550 ] = ( unsigned char )index->custom;
   index->changed = F;
   index->cacheVersion = index->version;
   if( index->memory != NULL )
      return writePage( index, 0, bytes );
   status = cacheFlush( index );
   if( status == RDD_OK && ! rddSysFileWriteAt( index->file, bytes, NTX_PAGE, 0 ) )
      status = RDD_WRITE_ERROR;

   return status;
}

static RddStatus enter( RddIndex *index, xBool write )
{
   RddStatus status;

   if( index->shared && ! rddLockWait( index->file, NTX_LOCK( index ), NTX_LOCK_LENGTH( index ), ! write, RDD_LOCK_WAIT ) )
      return RDD_LOCK_FAILED;
   status = readHeader( index, F );
   if( status != RDD_OK && index->shared )
      rddSysFileUnlock( index->file, NTX_LOCK( index ), NTX_LOCK_LENGTH( index ) );
   // Another program changed the index: the pages in memory are old
   if( index->version != index->cacheVersion )
   {
      cacheDrop( index );
      index->cacheVersion = index->version;
   }

   return status;
}

static RddStatus leave( RddIndex *index, RddStatus status )
{
   if( status == RDD_OK && index->changed )
      status = writeHeader( index );
   if( status != RDD_OK )
      cacheDrop( index );
   if( index->shared && ! rddSysFileUnlock( index->file, NTX_LOCK( index ), NTX_LOCK_LENGTH( index ) ) && status == RDD_OK )
      status = RDD_LOCK_FAILED;

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Search and traversal
   --------------------------------------------------------------------------------------------- */

static RddStatus findKey( RddIndex *index, const NtxKey *key, size_t length, xBool records, xBool strict, xBool backwards, NtxCursor *cursor )
{
   NtxNode     *node = malloc( sizeof( NtxNode ) );
   NtxCursor    route;
   uint32_t     number = index->root;
   unsigned int slot;
   unsigned int candidate;
   int          order;
   RddStatus    status = RDD_OK;

   memset( &route, 0, sizeof( route ) );
   cursor->valid = F;
   while( status == RDD_OK && number != 0 )
   {
      if( route.depth == NTX_DEPTH )
      {
         status = RDD_CORRUPT_FILE;
         break;
      }
      route.path[ route.depth++ ] = number;
      status = load( index, number, node );
      if( status != RDD_OK )
         break;
      slot = IIF( backwards, node->count, 0 );
      if( key != NULL )
      {
         for( slot = 0; slot < node->count; ++slot )
         {
            order = compare( index, &node->keys[ slot ], key, length, records );
            if( order > 0 || ( order == 0 && IIF( backwards, strict, ! strict ) ) )
               break;
         }
      }
      candidate = IIF( backwards, slot - 1, slot );
      if( candidate < node->count )
      {
         route.key = node->keys[ candidate ];
         route.slots[ route.depth - 1 ] = candidate;
         route.valid = T;
         *cursor = route;
      }
      route.slots[ route.depth - 1 ] = slot;
      number = node->children[ slot ];
   }
   free( node );

   return status;
}

static RddStatus step( RddIndex *index, NtxCursor *cursor, xBool backwards )
{
   NtxNode     *node;
   uint32_t     number;
   unsigned int slot = 0;
   unsigned int current;
   xBool        found = F;
   RddStatus    status;

   if( ! cursor->valid )
      return RDD_OK;
   node = malloc( sizeof( NtxNode ) );
   number = cursor->path[ cursor->depth - 1 ];
   current = cursor->slots[ cursor->depth - 1 ];
   status = load( index, number, node );
   if( status == RDD_OK && current >= node->count )
      status = RDD_CORRUPT_FILE;
   if( status == RDD_OK && node->children[ current + IIF( backwards, 0, 1 ) ] != 0 )
   {
      slot = current + IIF( backwards, 0, 1 );
      while( status == RDD_OK && ! found )
      {
         cursor->slots[ cursor->depth - 1 ] = slot;
         number = node->children[ slot ];
         if( cursor->depth == NTX_DEPTH )
            status = RDD_CORRUPT_FILE;
         else
         {
            cursor->path[ cursor->depth++ ] = number;
            status = load( index, number, node );
         }
         if( status == RDD_OK )
         {
            slot = IIF( backwards, node->count, 0 );
            found = node->children[ slot ] == 0;
         }
      }
      if( status == RDD_OK && node->count == 0 )
         status = RDD_CORRUPT_FILE;
      slot = IIF( backwards, node->count - 1, 0 );
   }
   else if( status == RDD_OK && IIF( backwards, current != 0, current + 1 < node->count ) )
   {
      slot = IIF( backwards, current - 1, current + 1 );
      found = T;
   }
   else
   {
      while( status == RDD_OK && ! found && cursor->depth > 1 )
      {
         --cursor->depth;
         number = cursor->path[ cursor->depth - 1 ];
         slot = cursor->slots[ cursor->depth - 1 ];
         status = load( index, number, node );
         if( status == RDD_OK && slot > node->count )
            status = RDD_CORRUPT_FILE;
         if( status == RDD_OK && IIF( backwards, slot != 0, slot < node->count ) )
         {
            slot -= IIF( backwards, 1, 0 );
            found = T;
         }
      }
   }
   if( status == RDD_OK && found )
   {
      cursor->key = node->keys[ slot ];
      cursor->slots[ cursor->depth - 1 ] = slot;
   }
   cursor->valid = status == RDD_OK && found;
   free( node );

   return status;
}

static RddStatus findExact( RddIndex *index, const NtxKey *key, NtxCursor *cursor )
{
   RddStatus status = findKey( index, key, index->length, index->sortRecNo, F, F, cursor );

   while( status == RDD_OK && ! index->sortRecNo && cursor->valid && compare( index, &cursor->key, key, index->length, F ) == 0 && cursor->key.record != key->record )
      status = step( index, cursor, F );

   return status;
}

static RddStatus findNext( RddIndex *index, const NtxKey *key, xBool backwards, NtxCursor *cursor )
{
   RddStatus status;

   if( index->sortRecNo )
      return findKey( index, key, index->length, T, T, backwards, cursor );
   status = findExact( index, key, cursor );
   if( status == RDD_OK && cursor->valid && compare( index, &cursor->key, key, index->length, T ) == 0 )
      return step( index, cursor, backwards );

   return findKey( index, key, index->length, T, T, backwards, cursor );
}

// Search and step in the order seen by the program: OrdDescend() reverses it without changing the file
static RddStatus orderFind( RddIndex *index, const NtxKey *key, size_t length, xBool backwards, NtxCursor *cursor )
{
   return findKey( index, key, length, F, F, backwards != index->reversed, cursor );
}

static RddStatus orderStep( RddIndex *index, NtxCursor *cursor, xBool backwards )
{
   return step( index, cursor, backwards != index->reversed );
}

static int scopeSide( const RddIndex *index, const NtxKey *key )
{
   int sign = IIF( index->reversed, -1, 1 );

   if( index->scoped[ 0 ] && compare( index, key, &index->scopes[ 0 ], index->scopeLengths[ 0 ], F ) * sign < 0 )
      return -1;
   if( index->scoped[ 1 ] && compare( index, key, &index->scopes[ 1 ], index->scopeLengths[ 1 ], F ) * sign > 0 )
      return 1;

   return 0;
}

static RddStatus edge( RddIndex *index, xBool bottom, NtxCursor *cursor )
{
   const NtxKey *key = IIF( index->scoped[ bottom ], &index->scopes[ bottom ], NULL );

   return orderFind( index, key, index->scopeLengths[ bottom ], bottom, cursor );
}

/* ---------------------------------------------------------------------------------------------
   Tree changes
   --------------------------------------------------------------------------------------------- */

static RddStatus insert( RddIndex *index, uint32_t number, NtxKey *entry, uint32_t *right, unsigned int depth )
{
   NtxNode     *node;
   NtxNode     *peer;
   uint32_t     child = 0;
   unsigned int slot = 0;
   unsigned int middle;
   RddStatus    status;

   *right = 0;
   if( depth == NTX_DEPTH )
      return RDD_CORRUPT_FILE;
   node = malloc( sizeof( NtxNode ) );
   status = load( index, number, node );
   while( status == RDD_OK && slot < node->count && compare( index, &node->keys[ slot ], entry, index->length, T ) < 0 )
      ++slot;
   if( status == RDD_OK && node->children[ slot ] != 0 )
      status = insert( index, node->children[ slot ], entry, &child, depth + 1 );
   if( status == RDD_OK && ( node->children[ slot ] == 0 || child != 0 ) )
   {
      memmove( node->keys + slot + 1, node->keys + slot, ( node->count - slot ) * sizeof( NtxKey ) );
      memmove( node->children + slot + 2, node->children + slot + 1, ( node->count - slot ) * sizeof( uint32_t ) );
      node->keys[ slot ] = *entry;
      node->children[ slot + 1 ] = child;
      ++node->count;
      if( node->count > index->maximum )
      {
         middle = node->count / 2;
         peer = malloc( sizeof( NtxNode ) );
         peer->count = node->count - middle - 1;
         memcpy( peer->keys, node->keys + middle + 1, peer->count * sizeof( NtxKey ) );
         memcpy( peer->children, node->children + middle + 1, ( peer->count + 1 ) * sizeof( uint32_t ) );
         *entry = node->keys[ middle ];
         node->count = middle;
         status = allocate( index, right );
         if( status == RDD_OK )
            status = save( index, *right, peer );
         free( peer );
      }
      if( status == RDD_OK )
         status = save( index, number, node );
   }
   free( node );

   return status;
}

static RddStatus balance( RddIndex *index, uint32_t number, NtxNode *node, unsigned int slot, xBool replaced )
{
   NtxNode     *child = malloc( sizeof( NtxNode ) );
   NtxNode     *left = NULL;
   NtxNode     *right = NULL;
   NtxNode     *first;
   NtxNode     *last;
   unsigned int minimum = index->maximum / 2;
   unsigned int separator;
   RddStatus    status = load( index, node->children[ slot ], child );

   if( status == RDD_OK && child->count >= minimum )
   {
      free( child );
      return IIF( replaced, save( index, number, node ), RDD_OK );
   }
   if( status == RDD_OK && slot != 0 )
   {
      left = malloc( sizeof( NtxNode ) );
      status = load( index, node->children[ slot - 1 ], left );
   }
   if( status == RDD_OK && slot < node->count )
   {
      right = malloc( sizeof( NtxNode ) );
      status = load( index, node->children[ slot + 1 ], right );
   }
   if( status == RDD_OK && left != NULL && left->count > minimum )
   {
      memmove( child->keys + 1, child->keys, child->count * sizeof( NtxKey ) );
      memmove( child->children + 1, child->children, ( child->count + 1 ) * sizeof( uint32_t ) );
      child->keys[ 0 ] = node->keys[ slot - 1 ];
      child->children[ 0 ] = left->children[ left->count ];
      node->keys[ slot - 1 ] = left->keys[ left->count - 1 ];
      --left->count;
      ++child->count;
      status = save( index, node->children[ slot - 1 ], left );
      if( status == RDD_OK )
         status = save( index, node->children[ slot ], child );
   }
   else if( status == RDD_OK && right != NULL && right->count > minimum )
   {
      child->keys[ child->count ] = node->keys[ slot ];
      child->children[ child->count + 1 ] = right->children[ 0 ];
      node->keys[ slot ] = right->keys[ 0 ];
      memmove( right->keys, right->keys + 1, ( right->count - 1 ) * sizeof( NtxKey ) );
      memmove( right->children, right->children + 1, right->count * sizeof( uint32_t ) );
      --right->count;
      ++child->count;
      status = save( index, node->children[ slot + 1 ], right );
      if( status == RDD_OK )
         status = save( index, node->children[ slot ], child );
   }
   else if( status == RDD_OK )
   {
      separator = IIF( left != NULL, slot - 1, slot );
      first = IIF( left != NULL, left, child );
      last = IIF( left != NULL, child, right );
      if( last == NULL || first->count + last->count + 1 > index->maximum )
         status = RDD_CORRUPT_FILE;
      else
      {
         first->keys[ first->count ] = node->keys[ separator ];
         memcpy( first->keys + first->count + 1, last->keys, last->count * sizeof( NtxKey ) );
         memcpy( first->children + first->count + 1, last->children, ( last->count + 1 ) * sizeof( uint32_t ) );
         first->count += last->count + 1;
         status = save( index, node->children[ separator ], first );
         if( status == RDD_OK )
            status = release( index, node->children[ separator + 1 ] );
         memmove( node->keys + separator, node->keys + separator + 1, ( node->count - separator - 1 ) * sizeof( NtxKey ) );
         memmove( node->children + separator + 1, node->children + separator + 2, ( node->count - separator - 1 ) * sizeof( uint32_t ) );
         --node->count;
      }
   }
   if( status == RDD_OK )
      status = save( index, number, node );
   free( child );
   free( left );
   free( right );

   return status;
}

static RddStatus removeKey( RddIndex *index, uint32_t number, const NtxCursor *target, unsigned int depth )
{
   NtxNode     *node = malloc( sizeof( NtxNode ) );
   NtxCursor   *previous;
   unsigned int slot = target->slots[ depth ];
   xBool        replaced = F;
   RddStatus    status = load( index, number, node );

   if( status == RDD_OK && depth + 1 == target->depth && node->children[ slot ] == 0 )
   {
      memmove( node->keys + slot, node->keys + slot + 1, ( node->count - slot - 1 ) * sizeof( NtxKey ) );
      --node->count;
      status = save( index, number, node );
      free( node );

      return status;
   }
   if( status == RDD_OK && depth + 1 == target->depth )
   {
      previous = malloc( sizeof( NtxCursor ) );
      *previous = *target;
      status = step( index, previous, T );
      if( status == RDD_OK && ! previous->valid )
         status = RDD_CORRUPT_FILE;
      if( status == RDD_OK )
      {
         node->keys[ slot ] = previous->key;
         status = removeKey( index, node->children[ slot ], previous, depth + 1 );
         replaced = T;
      }
      free( previous );
   }
   else if( status == RDD_OK && node->children[ slot ] != 0 )
      status = removeKey( index, node->children[ slot ], target, depth + 1 );
   else if( status == RDD_OK )
   {
      free( node );
      return RDD_OK;
   }
   if( status == RDD_OK )
      status = balance( index, number, node, slot, replaced );
   free( node );

   return status;
}

static RddStatus change( RddIndex *index, const NtxKey *removed, const NtxKey *added )
{
   NtxCursor *cursor = malloc( sizeof( NtxCursor ) );
   NtxNode   *node = malloc( sizeof( NtxNode ) );
   NtxKey     entry;
   uint32_t   right = 0;
   uint32_t   number;
   RddStatus  status = RDD_OK;

   if( removed != NULL && added != NULL && compare( index, removed, added, index->length, T ) == 0 )
      removed = added = NULL;
   if( removed != NULL )
   {
      status = findExact( index, removed, cursor );
      if( status == RDD_OK && cursor->valid && compare( index, &cursor->key, removed, index->length, T ) == 0 )
      {
         index->changed = T;
         status = removeKey( index, index->root, cursor, 0 );
         if( status == RDD_OK )
            status = load( index, index->root, node );
         if( status == RDD_OK && node->count == 0 && node->children[ 0 ] != 0 )
         {
            number = index->root;
            index->root = node->children[ 0 ];
            status = release( index, number );
         }
      }
   }
   if( status == RDD_OK && added != NULL )
   {
      status = findKey( index, added, index->length, ! index->unique, F, F, cursor );
      if( status == RDD_OK && ( ! cursor->valid || compare( index, &cursor->key, added, index->length, ! index->unique ) != 0 ) )
      {
         index->changed = T;
         entry = *added;
         status = insert( index, index->root, &entry, &right, 0 );
         if( status == RDD_OK && right != 0 )
         {
            node->count = 1;
            node->keys[ 0 ] = entry;
            node->children[ 0 ] = index->root;
            node->children[ 1 ] = right;
            status = allocate( index, &number );
            if( status == RDD_OK )
               status = save( index, number, node );
            index->root = number;
         }
      }
   }
   free( cursor );
   free( node );

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Building
   --------------------------------------------------------------------------------------------- */

static void sortKeys( RddIndex *index, unsigned char *keys, unsigned char *scratch, size_t count, size_t stride )
{
   NtxKey left;
   NtxKey right;
   size_t middle = count / 2;
   size_t first = 0;
   size_t second = middle;
   size_t output = 0;

   if( count < 2 )
      return;
   sortKeys( index, keys, scratch, middle, stride );
   sortKeys( index, keys + middle * stride, scratch, count - middle, stride );
   while( first < middle || second < count )
   {
      if( first < middle && second < count )
      {
         memcpy( &left, keys + first * stride, stride );
         memcpy( &right, keys + second * stride, stride );
      }
      if( second == count || ( first < middle && compare( index, &left, &right, index->length, T ) <= 0 ) )
         memcpy( scratch + output++ * stride, keys + first++ * stride, stride );
      else
         memcpy( scratch + output++ * stride, keys + second++ * stride, stride );
   }
   memcpy( keys, scratch, count * stride );
}

static RddStatus build( RddIndex *index, const OrdCondOpts *opts )
{
   RddArea       *area = index->area;
   size_t         stride = sizeof( uint32_t ) + index->length;
   char          *record = malloc( area->schema->recordLength );
   unsigned char *keys = NULL;
   unsigned char *scratch = NULL;
   NtxNode       *root = calloc( 1, sizeof( NtxNode ) );
   RddIndex      *source = IIF( opts != NULL && opts->useCurrent && opts->record <= 0 && ! index->custom, area->order, NULL );
   NtxCursor      cursor;
   NtxKey         key;
   uint64_t       count = 0;
   uint64_t       first = 1;
   uint64_t       last;
   uint64_t       visited = 0;
   uint64_t       added = 0;
   uint64_t       i;
   xBool          stopped = F;
   xBool          entered = F;
   RddStatus      status = rddAreaRecordCount( area, &count );

   last = IIF( index->custom, 0, count );
   if( opts != NULL && opts->record > 0 )
   {
      first = ( uint64_t )opts->record;
      last = MIN( first, count );
   }
   else if( opts != NULL && ( opts->rest || opts->next > 0 || opts->whileCondition != NULL ) )
      first = IIF( opts->start > 0, ( uint64_t )opts->start, area->recNo );
   if( status == RDD_OK && count > UINT32_MAX )
      status = RDD_FIELD_OVERFLOW;
   if( status == RDD_OK )
   {
      keys = malloc( ( size_t )count * stride + 1 );
      scratch = malloc( ( size_t )count * stride + 1 );
   }
   // USECURRENT: the records in the controlling order and its scope, from the top or from the start record
   if( status == RDD_OK && source != NULL )
   {
      status = enter( source, F );
      entered = status == RDD_OK;
      if( entered && ( opts->rest || opts->next > 0 || opts->whileCondition != NULL ) && first >= 1 && first <= count )
      {
         status = rddTableRead( area, first, record );
         if( status == RDD_OK )
         {
            recordKey( source, record, first, &key );
            status = findExact( source, &key, &cursor );
         }
      }
      else if( entered )
         status = edge( source, F, &cursor );
      first = IIF( status == RDD_OK && cursor.valid && scopeSide( source, &cursor.key ) == 0, cursor.key.record, last + 1 );
   }
   i = first;
   while( status == RDD_OK && ! stopped && i >= 1 && i <= last )
   {
      status = rddTableRead( area, i, record );
      if( status != RDD_OK )
         break;
      if( opts != NULL && opts->whileCondition != NULL && ! rddRecordCondition( area, opts->whileCondition, opts->cargo, record, i ) )
         break;
      ++visited;
      if( recordIncluded( index, record, i ) )
      {
         recordKey( index, record, i, &key );
         memcpy( keys + added++ * stride, &key, stride );
      }
      if( opts != NULL && opts->eval != NULL && ( opts->every <= 1 || visited % ( uint64_t )opts->every == 0 ) )
         stopped = ! rddRecordCondition( area, opts->eval, opts->cargo, record, i );
      if( opts != NULL && opts->next > 0 && visited >= ( uint64_t )opts->next )
         stopped = T;
      if( source != NULL )
      {
         status = orderStep( source, &cursor, F );
         i = IIF( status == RDD_OK && cursor.valid && scopeSide( source, &cursor.key ) == 0, cursor.key.record, last + 1 );
      }
      else
         ++i;
   }
   if( entered )
      status = leave( source, status );
   count = added;
   if( status == RDD_OK )
   {
      sortKeys( index, keys, scratch, ( size_t )count, stride );
      cacheDrop( index );
      index->capacity = 16;
      index->memory = calloc( index->capacity, NTX_PAGE );
      index->pages = 2;
      index->root = 1;
      index->freePage = 0;
      status = save( index, 1, root );
   }
   for( i = 0; status == RDD_OK && i < count; ++i )
   {
      memcpy( &key, keys + i * stride, stride );
      status = change( index, NULL, &key );
   }
   if( status == RDD_OK )
      status = writeHeader( index );
   if( status == RDD_OK && ( ! rddSysFileWriteAt( index->file, index->memory, ( size_t )index->pages * NTX_PAGE, 0 ) || ! rddSysFileTrunc( index->file, ( int64_t )index->pages * NTX_PAGE ) ) )
      status = RDD_WRITE_ERROR;
   free( index->memory );
   index->memory = NULL;
   free( record );
   free( keys );
   free( scratch );
   free( root );

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Work area indexes
   --------------------------------------------------------------------------------------------- */

static void closeIndex( RddIndex *index )
{
   cacheDrop( index );
   rddSysFileClose( index->file );
   free( index->bag );
   free( index );
}

static void appendIndex( RddArea *area, RddIndex *index )
{
   RddIndex **position = &area->indexes;

   while( *position != NULL )
      position = &( *position )->next;
   *position = index;
}

void rddOrderCloseAll( RddArea *area )
{
   RddIndex *index;

   while( area->indexes != NULL )
   {
      index = area->indexes;
      area->indexes = index->next;
      closeIndex( index );
   }
   area->order = NULL;
}

RddStatus rddOrderCreate( RddArea *area, const char *path, const char *name, const char *expression, const DbKey *key, xBool unique, const RddCondition *condition )
{
   const OrdCondOpts *opts = IIF( condition->set, &condition->opts, NULL );
   const char        *tag = IIF( name != NULL && *name != 0, name, NULL );
   RddIndex          *index;
   RddValue           value;
   char               type = rddKeyType( key );
   size_t             i;
   RddStatus          status = rddAreaFlush( area );

   if( status == RDD_OK && area->readOnly )
      status = RDD_READ_ONLY;
   if( status == RDD_OK && ! rddTableExclusive( area ) )
      status = RDD_SHARED_OPERATION;
   if( status == RDD_OK && ( type == 0 || strlen( expression ) > RDD_MAX_EXPRESSION ) )
      status = RDD_INVALID_ARGUMENT;
   if( status != RDD_OK )
      return status;

   index = calloc( 1, sizeof( RddIndex ) );
   index->area = area;
   index->key = *key;
   index->type = type;
   index->unique = unique;
   index->descending = opts != NULL && opts->descending;
   index->custom = opts != NULL && opts->custom;
   index->shared = area->shared;
   index->largeFile = ! area->driver->standard;
   index->sortRecNo = ! area->driver->standard;
   index->tagged = tag != NULL;
   index->forCondition = IIF( opts != NULL && opts->forCondition != NULL, opts->forCondition, key->forCondition );
   index->forData = IIF( opts != NULL && opts->forCondition != NULL, opts->cargo, key->cargo );
   switch( type )
   {
   case 'C':
      rddKeyValue( area, key, area->record, area->recNo, &value );
      index->length = ( unsigned int )rddTextFit( value.c, strlen( value.c ), NTX_KEY );
      break;

   case 'N':
      index->length = ( unsigned int )IIF( key->length > 0, key->length, 10 );
      index->decimals = ( unsigned int )MAX( key->decimals, 0 );
      break;

   case 'D':
      index->length = 8;
      break;

   default:
      index->length = 1;
   }
   if( index->length == 0 || index->length > NTX_KEY || ( index->decimals != 0 && index->decimals + 2 > index->length ) )
   {
      free( index );
      return RDD_INVALID_ARGUMENT;
   }
   index->maximum = ( ( NTX_PAGE - 2 ) / ( index->length + 10 ) - 1 ) & ~1u;
   strcpy( index->expression, expression );
   if( opts != NULL && opts->forExpression != NULL )
      memcpy( index->forExpression, opts->forExpression, MIN( strlen( opts->forExpression ), ( size_t )RDD_MAX_EXPRESSION ) );
   index->bag = bagName( path );
   tag = IIF( tag != NULL, tag, index->bag );
   for( i = 0; i < 10 && tag[ i ] != 0; ++i )
      index->name[ i ] = ( char )IIF( tag[ i ] >= 'a' && tag[ i ] <= 'z', tag[ i ] - 'a' + 'A', tag[ i ] );

   index->file = rddSysFileCreate( path );
   if( index->file == NULL )
   {
      free( index->bag );
      free( index );
      return RDD_CREATE_ERROR;
   }
   status = build( index, opts );
   if( ! rddSysFileClose( index->file ) && status == RDD_OK )
      status = RDD_CLOSE_ERROR;
   index->file = rddSysFileOpen( path, area->shared, F );
   if( index->file == NULL )
   {
      free( index->bag );
      free( index );
      return IIF( status == RDD_OK, RDD_OPEN_ERROR, status );
   }
   if( status != RDD_OK )
   {
      closeIndex( index );
      return status;
   }
   if( opts == NULL || ! opts->additive )
      rddOrderCloseAll( area );
   appendIndex( area, index );
   area->order = index;

   return RDD_OK;
}

RddStatus rddOrderOpen( RddArea *area, const char *path, const DbKey *key )
{
   RddIndex *index;
   RddFile  *file;
   char      type = rddKeyType( key );
   RddStatus status;

   if( type == 0 )
      return RDD_INVALID_ARGUMENT;
   file = rddSysFileOpen( path, area->shared, area->readOnly );
   if( file == NULL )
      return RDD_OPEN_ERROR;
   index = calloc( 1, sizeof( RddIndex ) );
   index->area = area;
   index->file = file;
   index->key = *key;
   index->type = type;
   index->forCondition = key->forCondition;
   index->forData = key->cargo;
   index->bag = bagName( path );
   index->shared = area->shared;
   if( index->shared && ! rddLockWait( file, NTX_LOCK( index ), NTX_LOCK_LENGTH( index ), T, RDD_LOCK_WAIT ) )
      status = RDD_LOCK_FAILED;
   else
      status = leave( index, readHeader( index, T ) );
   if( status == RDD_OK && index->forExpression[ 0 ] != 0 && index->forCondition == NULL )
      status = RDD_INVALID_ARGUMENT;
   if( status == RDD_OK && ( ( type == 'D' && index->length != 8 ) || ( type == 'L' && index->length != 1 ) ) )
      status = RDD_FIELD_TYPE;
   if( status != RDD_OK )
   {
      closeIndex( index );
      return status;
   }
   appendIndex( area, index );
   if( area->order == NULL )
      area->order = index;

   return RDD_OK;
}

int rddOrderCount( RddArea *area )
{
   RddIndex *index;
   int       count = 0;

   for( index = area->indexes; index != NULL; index = index->next )
      ++count;

   return count;
}

RddIndex *rddOrderAt( RddArea *area, int position )
{
   RddIndex *index = area->indexes;

   if( position == 0 )
      return area->order;
   while( index != NULL && --position > 0 )
      index = index->next;

   return IIF( position == 0, index, NULL );
}

int rddOrderPosition( RddArea *area, const RddIndex *index )
{
   RddIndex *item;
   int       position = 1;

   for( item = area->indexes; item != NULL; item = item->next )
   {
      if( item == index )
         return position;
      ++position;
   }

   return 0;
}

const char *rddOrderName( const RddIndex *index )
{
   return index->name;
}

const char *rddOrderBag( const RddIndex *index )
{
   return index->bag;
}

const char *rddOrderExpression( const RddIndex *index )
{
   return index->expression;
}

const char *rddOrderFor( const RddIndex *index )
{
   return index->forExpression;
}

xBool rddOrderUnique( const RddIndex *index )
{
   return index->unique;
}

RddStatus rddOrderRebuild( RddArea *area, const RddCondition *condition )
{
   RddIndex   *index;
   OrdCondOpts eval;
   RddStatus   status = rddAreaFlush( area );

   memset( &eval, 0, sizeof( eval ) );
   if( condition != NULL && condition->set )
   {
      eval.eval = condition->opts.eval;
      eval.every = condition->opts.every;
      eval.cargo = condition->opts.cargo;
   }
   if( status == RDD_OK && area->readOnly )
      status = RDD_READ_ONLY;
   if( status == RDD_OK && ! rddTableExclusive( area ) )
      status = RDD_SHARED_OPERATION;
   for( index = area->indexes; status == RDD_OK && index != NULL; index = index->next )
   {
      status = enter( index, T );
      if( status == RDD_OK )
         status = leave( index, build( index, &eval ) );
   }

   return status;
}

RddStatus rddOrderCommit( RddArea *area )
{
   RddIndex *index;

   if( area->readOnly )
      return RDD_OK;
   for( index = area->indexes; index != NULL; index = index->next )
   {
      if( ! rddSysFileCommit( index->file ) )
         return RDD_WRITE_ERROR;
   }

   return RDD_OK;
}

RddStatus rddOrderPrepare( RddArea *area )
{
   RddIndex *index;
   char     *record = NULL;
   RddStatus status = RDD_OK;

   if( ! area->appended )
   {
      record = malloc( area->schema->recordLength );
      status = rddTableRead( area, area->recNo, record );
   }
   // A custom order changes only with OrdKeyAdd() and OrdKeyDel()
   for( index = area->indexes; status == RDD_OK && index != NULL; index = index->next )
   {
      index->inserted = ! index->custom && recordIncluded( index, area->record, area->recNo );
      if( index->inserted )
         recordKey( index, area->record, area->recNo, &index->newKey );
      index->included = ! index->custom && record != NULL && recordIncluded( index, record, area->recNo );
      if( index->included )
         recordKey( index, record, area->recNo, &index->oldKey );
   }
   free( record );

   return status;
}

// OrdKeyAdd() and OrdKeyDel(): the key of the current record into or out of a custom order
RddStatus rddOrderKeyChange( RddArea *area, RddIndex *index, xBool adding, xBool *done )
{
   NtxKey    key;
   RddStatus status = rddAreaFlush( area );

   *done = F;
   if( status == RDD_OK && ! index->custom )
      status = RDD_UNSUPPORTED;
   if( status == RDD_OK && area->readOnly )
      status = RDD_READ_ONLY;
   if( status != RDD_OK || area->eof || ! recordIncluded( index, area->record, area->recNo ) )
      return status;
   recordKey( index, area->record, area->recNo, &key );
   status = enter( index, T );
   if( status != RDD_OK )
      return status;
   status = change( index, IIF( adding, NULL, &key ), IIF( adding, &key, NULL ) );
   *done = status == RDD_OK && index->changed;

   return leave( index, status );
}

RddStatus rddOrderApply( RddArea *area )
{
   RddIndex *index;
   RddStatus status = RDD_OK;

   for( index = area->indexes; status == RDD_OK && index != NULL; index = index->next )
   {
      if( index->included || index->inserted )
         status = enter( index, T );
      if( status == RDD_OK && ( index->included || index->inserted ) )
         status = leave( index, change( index, IIF( index->included, &index->oldKey, NULL ), IIF( index->inserted, &index->newKey, NULL ) ) );
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Navigation by the controlling order
   --------------------------------------------------------------------------------------------- */

static RddStatus enterScope( RddIndex *index, xBool backwards, NtxCursor *cursor )
{
   int scope;

   if( ! cursor->valid )
      return RDD_OK;
   scope = scopeSide( index, &cursor->key );
   if( ( ! backwards && scope < 0 ) || ( backwards && scope > 0 ) )
      return edge( index, backwards, cursor );

   return RDD_OK;
}

static RddStatus positionCursor( RddIndex *index, NtxCursor *cursor, xBool backwards, xBool skipDeleted, xBool *positioned )
{
   RddStatus status = RDD_OK;

   *positioned = F;
   while( status == RDD_OK && cursor->valid && scopeSide( index, &cursor->key ) == 0 && ! *positioned )
   {
      status = rddAreaGoTo( index->area, cursor->key.record );
      if( status == RDD_OK && rddAccept( index->area, skipDeleted ) )
         *positioned = T;
      else if( status == RDD_OK )
         status = orderStep( index, cursor, backwards );
   }

   return status;
}

RddStatus rddOrderBoundary( RddArea *area, xBool bottom, xBool skipDeleted )
{
   RddIndex *index = area->order;
   NtxCursor cursor;
   xBool     positioned = F;
   RddStatus status = rddAreaFlush( area );

   if( status == RDD_OK )
      status = enter( index, F );
   if( status != RDD_OK )
      return status;
   status = edge( index, bottom, &cursor );
   if( status == RDD_OK )
      status = positionCursor( index, &cursor, bottom, skipDeleted, &positioned );
   status = leave( index, status );
   if( status == RDD_OK && ! positioned )
      status = rddAreaGoTo( area, 0 );

   return status;
}

RddStatus rddOrderSkip( RddArea *area, int64_t records, xBool skipDeleted )
{
   RddIndex *index = area->order;
   NtxCursor cursor;
   NtxKey    key;
   uint64_t  remaining = IIF( records > 0, ( uint64_t )records, ( uint64_t )( -( records + 1 ) ) + 1 );
   xBool     backwards = records < 0;
   xBool     positioned = T;
   RddStatus status;

   if( ! backwards && area->eof )
   {
      area->bof = F;
      return RDD_OK;
   }
   status = rddAreaFlush( area );
   if( status == RDD_OK )
      status = enter( index, F );
   if( status != RDD_OK )
      return status;
   if( area->eof )
      status = edge( index, T, &cursor );
   else
   {
      recordKey( index, area->record, area->recNo, &key );
      status = findNext( index, &key, backwards != index->reversed, &cursor );
   }
   if( status == RDD_OK )
      status = enterScope( index, backwards, &cursor );
   while( status == RDD_OK && remaining != 0 && positioned )
   {
      status = positionCursor( index, &cursor, backwards, skipDeleted, &positioned );
      if( status == RDD_OK && positioned && --remaining != 0 )
         status = orderStep( index, &cursor, backwards );
   }
   status = leave( index, status );
   if( status == RDD_OK && ! positioned && ! backwards )
   {
      status = rddAreaGoTo( area, 0 );
      area->bof = F;
   }
   else if( status == RDD_OK && ! positioned )
   {
      status = rddOrderBoundary( area, F, skipDeleted );
      area->bof = T;
   }

   return status;
}

static RddStatus seekLast( RddIndex *index, const NtxKey *key, size_t length, xBool skipDeleted, xBool *found )
{
   NtxCursor cursor;
   xBool     positioned = F;
   RddStatus status = orderFind( index, key, length, T, &cursor );

   if( status == RDD_OK )
      status = enterScope( index, T, &cursor );
   if( status == RDD_OK )
      status = positionCursor( index, &cursor, T, skipDeleted, &positioned );
   *found = status == RDD_OK && positioned && memcmp( cursor.key.value, key->value, length ) == 0;

   return status;
}

RddStatus rddOrderSeek( RddArea *area, const RddValue *value, xBool softSeek, xBool last, xBool skipDeleted )
{
   RddIndex *index = area->order;
   NtxCursor cursor;
   NtxKey    key;
   size_t    length;
   xBool     positioned = F;
   xBool     found = F;
   RddStatus status;

   if( value->type != index->type )
      return RDD_FIELD_TYPE;
   length = rddKeyEncode( value, index->length, index->decimals, ( char * )key.value );
   key.record = 0;
   status = rddAreaFlush( area );
   if( status == RDD_OK )
      status = enter( index, F );
   if( status != RDD_OK )
      return status;
   if( last )
      status = seekLast( index, &key, length, skipDeleted, &found );
   if( status == RDD_OK && ! found )
   {
      status = orderFind( index, &key, length, F, &cursor );
      if( status == RDD_OK )
         status = enterScope( index, F, &cursor );
      if( status == RDD_OK )
         status = positionCursor( index, &cursor, F, skipDeleted, &positioned );
      found = positioned && memcmp( cursor.key.value, key.value, length ) == 0;
   }
   else
      positioned = found;
   status = leave( index, status );
   if( status == RDD_OK )
   {
      area->found = found;
      if( ! positioned || ( ! found && ! softSeek ) )
      {
         status = rddAreaGoTo( area, 0 );
         area->bof = area->recNo == 1;
      }
   }

   return status;
}

RddStatus rddOrderSkipUnique( RddArea *area, xBool backwards, xBool skipDeleted )
{
   RddIndex *index = area->order;
   NtxKey    current;
   NtxKey    key;
   RddStatus status = RDD_OK;
   xBool     same = T;

   if( area->eof )
      return rddOrderSkip( area, IIF( backwards, -1, 1 ), skipDeleted );
   recordKey( index, area->record, area->recNo, &current );
   while( status == RDD_OK && same )
   {
      status = rddOrderSkip( area, IIF( backwards, -1, 1 ), skipDeleted );
      if( status == RDD_OK && ( area->eof || area->bof ) )
         break;
      if( status == RDD_OK )
      {
         recordKey( index, area->record, area->recNo, &key );
         same = memcmp( key.value, current.value, index->length ) == 0;
      }
   }

   return status;
}

/* ---------------------------------------------------------------------------------------------
   Scopes and key counting
   --------------------------------------------------------------------------------------------- */

RddStatus rddOrderScope( RddArea *area, int scope, const RddValue *value, RddValue *previous, char *text )
{
   RddIndex *index = area->order;

   memset( previous, 0, sizeof( RddValue ) );
   previous->c = text;
   *text = 0;
   if( scope != TOPSCOPE && scope != BOTTOMSCOPE )
      return RDD_INVALID_ARGUMENT;
   if( value != NULL && value->type != index->type )
      return RDD_FIELD_TYPE;
   if( index->scoped[ scope ] )
      rddKeyDecode( index->type, ( const char * )index->scopes[ scope ].value, index->scopeLengths[ scope ], previous, text );
   index->scoped[ scope ] = value != NULL;
   index->counted = F;
   if( value != NULL )
      index->scopeLengths[ scope ] = rddKeyEncode( value, index->length, index->decimals, ( char * )index->scopes[ scope ].value );

   return RDD_OK;
}

void rddOrderKeyValue( RddArea *area, RddValue *value, char *text )
{
   NtxKey key;

   memset( value, 0, sizeof( RddValue ) );
   value->c = text;
   *text = 0;
   if( area->order == NULL || area->eof )
      return;
   recordKey( area->order, area->record, area->recNo, &key );
   rddKeyDecode( area->order->type, ( const char * )key.value, area->order->length, value, text );
}

static xBool before( const RddIndex *index, const NtxKey *key, const NtxBound *bound )
{
   return bound->key != NULL && compare( index, key, bound->key, bound->length, bound->records ) < 0;
}

static xBool after( const RddIndex *index, const NtxKey *key, const NtxBound *bound )
{
   return bound->key != NULL && compare( index, key, bound->key, bound->length, bound->records ) > 0;
}

static RddStatus countKeys( RddIndex *index, uint32_t number, const NtxBound *lower, const NtxBound *upper, uint64_t *count, unsigned int depth )
{
   NtxNode     *node;
   unsigned int slot;
   RddStatus    status;

   if( depth == NTX_DEPTH )
      return RDD_CORRUPT_FILE;
   node = malloc( sizeof( NtxNode ) );
   status = load( index, number, node );
   for( slot = 0; status == RDD_OK && slot <= node->count; ++slot )
   {
      if( node->children[ slot ] != 0 && ( slot == node->count || ! before( index, &node->keys[ slot ], lower ) ) && ( slot == 0 || ! after( index, &node->keys[ slot - 1 ], upper ) ) )
         status = countKeys( index, node->children[ slot ], lower, upper, count, depth + 1 );
      if( slot < node->count && after( index, &node->keys[ slot ], upper ) )
         break;
      if( slot < node->count && ! before( index, &node->keys[ slot ], lower ) )
         ++*count;
   }
   free( node );

   return status;
}

// The scope below (side 0) or above (side 1) the keys in the order of the file
static NtxBound scopeBound( const RddIndex *index, int side )
{
   int      scope = IIF( index->reversed, 1 - side, side );
   NtxBound bound = { IIF( index->scoped[ scope ], &index->scopes[ scope ], NULL ), index->scopeLengths[ scope ], F };

   return bound;
}

RddStatus rddOrderKeyCount( RddArea *area, RddIndex *index, uint64_t *count )
{
   NtxBound  lower = scopeBound( index, 0 );
   NtxBound  upper = scopeBound( index, 1 );
   RddStatus status = rddAreaFlush( area );

   *count = 0;
   if( status == RDD_OK )
      status = enter( index, F );
   if( status != RDD_OK )
      return status;
   if( ! index->counted || index->countVersion != index->version )
   {
      index->count = 0;
      status = countKeys( index, index->root, &lower, &upper, &index->count, 0 );
      index->counted = status == RDD_OK;
      index->countVersion = index->version;
   }
   if( status == RDD_OK )
      *count = index->count;

   return leave( index, status );
}

RddStatus rddOrderKeyNo( RddArea *area, RddIndex *index, uint64_t *number )
{
   NtxKey    key;
   NtxBound  lower = scopeBound( index, 0 );
   NtxBound  upper = scopeBound( index, 1 );
   NtxBound  current = { &key, index->length, T };
   RddStatus status = rddAreaFlush( area );

   *number = 0;
   if( status != RDD_OK || area->eof || ! recordIncluded( index, area->record, area->recNo ) )
      return status;
   recordKey( index, area->record, area->recNo, &key );
   if( scopeSide( index, &key ) != 0 )
      return RDD_OK;
   status = enter( index, F );
   if( status == RDD_OK )
      status = leave( index, countKeys( index, index->root, IIF( index->reversed, &current, &lower ), IIF( index->reversed, &upper, &current ), number, 0 ) );

   return status;
}

// OrdDescend(): the direction seen by the program before the call; NIL keeps it
xBool rddOrderDescend( RddIndex *index, int newDescend )
{
   xBool  current = index->descending != index->reversed;
   NtxKey scope;
   size_t length;
   xBool  scoped;

   if( newDescend != NIL && ( newDescend != 0 ) != current )
   {
      scope = index->scopes[ 0 ];
      length = index->scopeLengths[ 0 ];
      scoped = index->scoped[ 0 ];
      index->scopes[ 0 ] = index->scopes[ 1 ];
      index->scopeLengths[ 0 ] = index->scopeLengths[ 1 ];
      index->scoped[ 0 ] = index->scoped[ 1 ];
      index->scopes[ 1 ] = scope;
      index->scopeLengths[ 1 ] = length;
      index->scoped[ 1 ] = scoped;
      index->reversed = ! index->reversed;
      index->counted = F;
   }

   return current;
}
