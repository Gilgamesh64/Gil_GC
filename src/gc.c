#include "gc.h"
#include "gc_internal.h"
#include <unistd.h>
#include <stdio.h>
#include <setjmp.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#define MIN(a,b) ((a) < (b) ? (a) : (b))

extern char __data_start;
extern char _edata;

extern char __bss_start;
extern char _end;

typedef struct block {
    size_t size;
   	bool free;
    bool marked;
    bool has_finalizer;
    bool has_finalized;
    struct block *next;
    struct block *prev;
} block_t;


static void* stack_bottom;
static block_t* heap_head = NULL;
static block_t* heap_tail = NULL;
static void* heap_end = NULL;

static size_t heap_size = 0;


typedef struct finalizer_entry {
    block_t* ptr;
    gc_finalizer_t fn;
    struct finalizer_entry* next;
} finalizer_entry_t;

static finalizer_entry_t* finalizers_head;



// --------------- CUSTOMIZATIONS --------------- 

bool gc_debug_allocator_enabled = false;
bool gc_debug_collector_enabled = false;
bool gc_debug_finalizers_enabled = false;
bool gc_debug_errors_enabled = false;

void gc_debug_allocator(void){ gc_debug_allocator_enabled = true; }
void gc_debug_collector(void){ gc_debug_collector_enabled = true; }
void gc_debug_finalizers(void) {gc_debug_finalizers_enabled = true; }
void gc_debug_errors(void) {gc_debug_errors_enabled = true; }
void gc_debug_all(void){
    gc_debug_allocator_enabled = true;
    gc_debug_collector_enabled = true;
    gc_debug_finalizers_enabled = true;
    gc_debug_errors_enabled = true;
}


static size_t max_heap_size = (size_t) - 1;
void gc_set_max_heap_size(size_t size){ max_heap_size = size; }




// --------------- ALLOCATOR --------------- 

static inline size_t align8(const size_t s);
static inline bool maybe_pointer(uintptr_t p);
static inline bool is_out_of_heap(const void* p);
static void* request_from_os(const size_t size);
static block_t* extend_heap(const size_t size);
static block_t* find_free_block(const size_t size);
static block_t* find_block_by_block_pointer(const block_t* block);
static block_t* find_block_by_data_pointer(const void* ptr);
//static block_t* find_block_containing(const void* ptr);
static void try_split_block(block_t* block, size_t size);
static void coalesce(block_t* block);
static void gc_free_no_sanitize(block_t* block);
static void print_block(const block_t* block);

// --------------- COLLECTOR --------------- 

static void try_mark(const uintptr_t* ptr);
static void scan_range(void* start, void* end);
static void mark_contents(const block_t* block);
static void gc_mark(void);
static void gc_sweep(void);


// --------------- FINALIZER ---------------  

static void gc_print_finalizers(void);
static void dummy_finalizer(void* ptr);
static bool gc_call_finalizer(block_t* block);
static bool gc_remove_finalizer(block_t* block);
static bool gc_realloc_finalizer(block_t* old, block_t* new);



///Retrieves the stack bottom by running this function before main in order to take the max possible stack address
__attribute__((constructor)) void before_main() {
    stack_bottom = __builtin_frame_address(0);
}




///Prints a block, yes, that's it
static void print_block(const block_t* block){
    printf("####################\n");

    printf("Block Address: %p \t Data Address: %p \t Next: %p \n", 
            block, 
            block + 1, 
            block->next
        );
    printf("Data Size: %zd \t Total Size: %zd \nFree: %s \t Marked: %s \n",
            block->size, 
            block->size + sizeof (block_t), 
            block->free? "True" : "False", 
            block->marked ? "True" : "False"
        );
    if(gc_debug_finalizers_enabled){
        printf("Has finalizer: %s \t Has Finalized: %s\n",
            block -> has_finalizer ? "True" : "False",
            block -> has_finalized ? "True" : "False"
        );
    }
    
    printf("####################\n\n");
}



// --------------- ALLOCATOR ---------------  


// --------------- ALLOCATOR PUBLIC --------------- 

/** Allocates a chunk of memory on the heap 
  * Caller should check if the return value is not NULL
  * @param size to allocate
  * @return pointer to the allocated chunk or NULL if failed to allocate
*/
void* gc_malloc(size_t size) {
    if (size == 0){
        GC_LOG_ALLOC("Size == 0 in function: 'gc_malloc'");
        return NULL;
    }

    size = align8(size);
    block_t* block = find_free_block(size);

    if (!block) { 
        block = extend_heap(size); //if find_free_block failed you can try to allocate the block extending the heap
        if (!block)                //if extend_heap failed it means the os could not allocate memory
            return NULL;           //malloc should return NULL
    } else {                       //use existing block
        block->free = false;
        block->has_finalizer = false;
        block->has_finalized = false;
        try_split_block(block, size);
    }

    GC_LOG_ALLOC("function: 'gc_malloc' successfully allocated a block: ");
    GC_INSPECT_BLOCK_ALLOCATOR(block);

    return (void* )(block + 1);     //returns the allocated block without the header
}

/** Allocates a chunk of memory on the heap 
  * Zeros all its contents and checks for overflow 
  * Shuld check if the return value is not NULL
  * @param element_number number of elements
  * @param element_size size of each element
  * @return pointer to the allocated chunk or NULL if failed to allocate
*/
void* gc_calloc(size_t element_number, size_t element_size){
    if(element_number == 0 || element_size == 0){
        GC_LOG_ALLOC("number or size == 0 in function: 'gc_calloc'");
        return NULL;
    }

    if (element_size != 0 && element_number > SIZE_MAX / element_size) {
        GC_LOG_ERROR("size overflow in function: 'gc_calloc'");
        return NULL; // overflow
    }

    size_t total = element_number * element_size;
    void* ptr = gc_malloc(total);
    if (!ptr){
      GC_LOG_ERROR("cannot allocate in function: 'gc_calloc'");
      return NULL;
    } 

    memset(ptr, 0, total);
    return ptr;
}

/** Reallocates a chunk of memory
  * First tries to shrink block
  * Then tries merging with neighbours, if merging fails calls malloc and frees previous block
  * @param ptr to reallocate, if NULL falls back to gc_malloc
  * @param new_size for the block, if NULL fall back to gc_free
  * @return new location of the pointer
*/
void* gc_realloc(void* ptr, size_t new_size){
    if (ptr == NULL){
        GC_LOG_ALLOC("calling 'gc_malloc' from 'gc_realloc' since ptr is null");
        return gc_malloc(new_size);
    }

    if (new_size == 0) {
        GC_LOG_ALLOC("calling 'gc_free' from 'gc_realloc' since size == 0");
        gc_free(ptr);
        return NULL;
    }

    if(is_out_of_heap(ptr)){
        GC_LOG_ERROR("ptr is out of heap in function: 'gc_realloc'");
        return NULL;
    }
    new_size = align8(new_size);
       
    block_t* block = find_block_by_data_pointer(ptr);

    
    if(!block){
        GC_LOG_ERROR("ptr is not heap allocated in function: 'gc_realloc'");
        return NULL;
    }
    

    if(block -> free){
        GC_LOG_ERROR("ptr is already free in function: 'gc_realloc'");
        return NULL;
    }
    
    if(block -> size >= new_size){
        GC_LOG_ALLOC("function: 'gc_realloc' was able to shrink the block in place");
        try_split_block(block, new_size);
        return ptr;
    }
    
    block_t* left = block -> prev;
    block_t* right = block -> next;

    //merge both sides
    if (left && right &&
        left->free && right->free &&
        (left->size + block->size + right->size + 2*sizeof(block_t)) >= new_size) {
        left -> free = false;
        left -> has_finalizer = block -> has_finalizer;
        left -> has_finalized = block -> has_finalized;
        left->size += block->size + right->size + 2*sizeof(block_t);
        left->next = right->next;
        if (left->next){
            left->next->prev = left;
        }
        else{
            heap_tail = left;
        }

        try_split_block(left, new_size);

        if(block -> has_finalizer) gc_realloc_finalizer(block, left);
        memmove((void*)(left + 1), ptr, block->size);
        

        GC_LOG_ALLOC("function: 'gc_realloc' was able to expand the block in place merging both sides");
        GC_INSPECT_BLOCK_ALLOCATOR(left);

        return (void*)(left + 1);
    }
    //merge right
    if (right && right->free &&
        (block->size + right->size + sizeof(block_t)) >= new_size) {

        block->size += right->size + sizeof(block_t);
        block->next = right->next;
        if (block->next){
            block->next->prev = block;
        }
        else{
            heap_tail = block;
        }
        try_split_block(block, new_size);

        GC_LOG_ALLOC("function: 'gc_realloc' was able to expand the block in place merging right");
        GC_INSPECT_BLOCK_ALLOCATOR(ptr);

        return ptr;
    }

    //merge left
    if (left && left->free &&
        (left->size + block->size + sizeof(block_t)) >= new_size) {
        left -> free = false;
        left -> has_finalizer = block -> has_finalizer;
        left -> has_finalized = block -> has_finalized;
        left->size += block->size + sizeof(block_t);
        left->next = block->next;
        if (left->next){
            left->next->prev = left;
        }
        else{
            heap_tail = left;
        }
        try_split_block(left, new_size);

        if(block -> has_finalizer) gc_realloc_finalizer(block, left);
        memmove((void*)(left + 1), ptr, block->size);

        
        GC_LOG_ALLOC("function: 'gc_realloc' was able to expand the block in place merging left");
        GC_INSPECT_BLOCK_ALLOCATOR(left);

        return (void*)(left + 1);
    }

    void* new_location = gc_malloc(new_size);
    block_t* new_block = (block_t*) new_location - 1;
    if (!new_location){
        GC_LOG_ALLOC("reallocation with 'gc_malloc' failed in function: 'gc_realloc'");
        return NULL;
    }

    if(block -> has_finalizer){
        new_block -> has_finalizer = block -> has_finalizer;
        new_block -> has_finalized = block -> has_finalized;
        gc_realloc_finalizer(block, new_block);
    }
    memcpy(new_location, ptr, MIN(block -> size, new_size));
    gc_free_no_sanitize(block);

    GC_LOG_ALLOC("function: 'gc_realloc' was able to reallocate block by performing 'gc_malloc' and 'gc_free'");
    GC_INSPECT_BLOCK_ALLOCATOR( (block_t* ) new_location - 1);

    return (void*) new_location;
}



/** Returns memory back to the allocator
  * It does NOT eliminate the contents of the memory chunk until it is over written
  * using a freed pointer will work unless the allocator writes something over the memory chunk
  * it is then UNDEFINED BEHAVIOUR and should not be done
  * @param ptr to free, if not heap allocated by gc_malloc() function will return before seg faults
  * @return true if freed correctly, otherwise false 
*/
bool gc_free(const void* ptr) {
    if (!ptr){
        GC_LOG_ALLOC("ptr is null in funtion: 'gc_free'");
        return false;
    }

    
    block_t* block = find_block_by_data_pointer(ptr);

    if(!block){               //TODO: make more polite
        GC_LOG_ALLOC("EROOOR TRIED TO FREE RANDOM ASS POINTER! \nPointer %p was not allocated via gc_malloc() \nYOU STOOPID\n", ptr);
        return false;
    }

    GC_LOG_ALLOC("block is being freed successfully in function: 'gc_free'");
    GC_INSPECT_BLOCK_ALLOCATOR(block);


    gc_free_no_sanitize(block);

    return true;
}



///Prints the entire heap
void gc_print_heap(void){
    printf("Current heap size: %zu \t Max heap size: %zu \t Head: %p,\t End: %p\n\n", 
                    heap_size, max_heap_size, heap_head, heap_end);
    
    if(!heap_head){
        GC_LOG_ALLOC("Head is null in function: 'print_heap'");
        return;
    } 

    printf("------ HEAP START ------\n");
    for(block_t* current = heap_head; current; current = current -> next){
        print_block(current);
    }
    printf("------HEAP END------\n\n");
}


// --------------- ALLOCATOR PRIVATE ---------------


/** Utility to round up the requested size to a multiple of 8 bytes (or
  * the alignment requirements of block_t).  This helps keep the data portion
  * of each allocation properly aligned.
  * '(s + 7)' checks if the number goes over the current multiple of 8
  * '~((size_t)7)' is the bit sequence: 11111000
  * a bitwise & between any number and 11111000 erases everything under '8' making the result a multiple of 8
  * for example s = 5, 5+7 = 12 = 00001100 & 11111000 = 00001000 = 8  
  * @param s number to round up to 8
  * @return the number rounded up to 8 
*/
static inline size_t align8(const size_t s) {
    return (s + 7) & ~((size_t)7);
}


/** Utility to exclude all pointers that surely are not heap allocated
  * It's not precise so further scan is required:
  * @param pointer to scan
  * @return true if pointer is out of heap bounds
*/
static inline bool is_out_of_heap(const void* p) {
    if (!heap_head)
        return true;

    uintptr_t addr = (uintptr_t)p;
    uintptr_t start = (uintptr_t)heap_head;
    uintptr_t end = (uintptr_t)heap_end;

    return addr < start || addr >= end;
}



/** Utility to exclude candidate pointers that are not pointer-like aligned 
  * 
*/
static inline bool maybe_pointer(uintptr_t p) {
    return (p % sizeof(void*) == 0);
}



/** Requests a chunk of memory from the os
  * @param size of the chunk
  * @return a void* to the first address
*/
static void* request_from_os(const size_t size) {
    void* p = sbrk(0);              //asks for 0 memory to store the first address
    if (sbrk(size) == (void* ) -1)  //allocate the chunk of memory and verify its validity
        return NULL;                //Don't question '(void* ) -1' it's sbrk being wacky

    GC_LOG_ALLOC(
        "EXTENDING HEAP\nby: %zu \nfrom (bytes): %zu \t to (bytes): %zu\nfrom (ptr): %p \t to (ptr): %p\n",
        size,
        heap_size,
        heap_size + size,
        p,
        (char*)p + size
      );

    heap_size += size;
    
    return p;
}



/** Allocate a new block by requesting memory from the OS.
  * @see void* request_from_os(size_t size)   
  * the returned pointer is inserted at the end of the doubly-linked list.
  * @param size to add to the heap
  * @return  pointer to the first element of the newly allocated block 
*/
static block_t* extend_heap(const size_t size) {
    block_t* block = request_from_os(sizeof(block_t) + size);   //header + actual size
    if (!block){
        GC_LOG_ERROR("failed to request memory from the OS");
        return NULL;
    }
    block->size = size;
    block->free = false;
    block -> marked = false;
    block->has_finalizer = false;
    block->has_finalized = false;
    block->next = NULL;
    block->prev = NULL;

    heap_end = (char *)block + sizeof(block_t) + size;

    if (!heap_head) {
        heap_head = block;
        heap_tail = block;
    } else {
        heap_tail->next = block;
        block->prev = heap_tail;
        heap_tail = block;
    }

    return block;
}



/** Scans the heap searching for the FIRST free block
  * first fit policy
  * @param size to allocate
  * @return a pointer to allocated block or NULL if there is no free block big enough
*/
static block_t* find_free_block(const size_t size) {
    for(block_t* current = heap_head; current; current = current -> next) {
        if (current->free && current->size >= size){
            GC_LOG_ALLOC("Found free block");
            GC_INSPECT_BLOCK_ALLOCATOR(current);
            return current;
        }
    }

    return NULL;
}



/** Retrieves a block containing a pointer, it's similar to:
  * @param ptr to scan
  * @return block if found one, NULL if not
*/
/*
static block_t* find_block_containing(const void* ptr) {
    block_t* current = heap_head;

    while (current) {
        void* start = (void* ) current;
        void* end   = (void* )((char* )((block_t*)start + 1) + current->size);
        if (ptr >= start && ptr < end) {
            return current;
        }

        current = current->next;
    }

    return NULL;
}

*/

/** Checks if the block is allocated by gc_malloc()
  * Should usually be called after previous boundary check
  * @see is_out_of_heap()
  * @param block to check
  * @return true if the block is allocated, false otherwise
*/
static block_t* find_block_by_block_pointer(const block_t* block){
    for(block_t* current = heap_head; current; current = current -> next) {
        if(!current -> free && current == block) return current;
    }
    return NULL;
}


/** Validates random pointers and retrieves the block associated to it if any
  * @param ptr to data portion of a block 
  * @return block | NULL
*/
static block_t* find_block_by_data_pointer(const void* ptr) {
    if(!ptr){
        return NULL;
    }
    uintptr_t addr = (uintptr_t) ptr;

    for (block_t* current = heap_head; current; current = current->next) {

        uintptr_t data = (uintptr_t)(current + 1);

        if (!current->free && addr == data)
            return current;
    }

    return NULL;
}



/** Splits block if it is 8B bigger then required
  * @param block maybe too big
  * @param size you wish the block to be near to
*/
static void try_split_block(block_t* block, size_t size){
    if (block->size >= size + sizeof(block_t) + 8) {
        /* block + 1 returns the data part of the block (without header)
           pointer arithmetic is based on the size of the type, adding 1 to block moves the pointer by sizeof(block_t), leaving out the header
           casting to char* unlocks 1B pointer arithmetic instead of sizeof(block_t) based one
           adding size we actually allocate the block
           we then have to cast it back to block_t*
        */
        block_t* new_block = (block_t *)((char *)(block + 1) + size); 
        new_block->size = block->size - size - sizeof(block_t);
        new_block->free = true;
        new_block->has_finalizer = false;
        new_block->has_finalized = false;
        new_block -> marked = false;
        new_block->next = block->next;
        new_block->prev = block;
        if (new_block->next){
            new_block->next->prev = new_block;
        }
        else{
          heap_tail = new_block;
        }
        block->next = new_block;
        block->size = size;
    }
}





/** Attempt to merge adjacent free blocks to reduce fragmentation
  * @param free block to merge  
*/
static void coalesce(block_t* block) {
    if(!block->free)
        return;

    while(block->next && block->next->free) {
        block_t* n = block->next;
        block->size += sizeof(block_t) + n->size;
        block->next = n->next;
        if (n->next)
            n->next->prev = block;
    }
    
    while(block->prev && block->prev->free) {
        block_t* p = block->prev;
        p->size += sizeof(block_t) + block->size;
        p->next = block->next;
        if (block->next)
            block->next->prev = p;
        block = p;
    }
    if(block -> next == NULL){
        heap_tail = block;
    }
}


/** Free called internally if you are sure the block is valid
  * @param block to free
*/
static void gc_free_no_sanitize(block_t* block){
    block->free = true;
    if(block -> has_finalizer) gc_remove_finalizer(block);
    coalesce(block);
}





// --------------- COLLECTOR --------------- 


// --------------- COLLRCTOR PUBLIC --------------- 

///Performs a full cycle, if gc_debug flag is active performs performance checks
void gc_cycle(void){
    if(heap_head == NULL) return;
    
    if(!gc_debug_allocator_enabled){
        gc_mark();
        gc_sweep();
    }
    else{
        struct timespec start, mark, end;

        clock_gettime(CLOCK_MONOTONIC, &start);

        GC_LOG_COLLECTOR("GC CYCLE STARTED");
        
        gc_mark();

        clock_gettime(CLOCK_MONOTONIC, &mark);

        gc_sweep();

        clock_gettime(CLOCK_MONOTONIC, &end);
        double tot = 
            (end.tv_sec - start.tv_sec) +
            (end.tv_nsec - start.tv_nsec) / 1e9;
        double mark_time = 
            (mark.tv_sec - start.tv_sec) +
            (mark.tv_nsec - start.tv_nsec) / 1e9;
        double sweep_time = 
            (end.tv_sec - mark.tv_sec) +
            ((end.tv_nsec - mark.tv_nsec) / 1e9);

        GC_LOG_COLLECTOR("GC CYCLE ENDED");

        printf("\n--------Performance: --------\nTotal: %f\tMark: %f\t Sweep: %f\n\n", tot, mark_time, sweep_time);
    }
}


//  --------------- COLLRCTOR PRIVATE --------------- 



/** Perform sanity checks and tries to determine if a pointer to a block is valid
  * In that case, retrieves the block and marks it
  * @param ptr to try mark
*/
static void try_mark(const uintptr_t* ptr){
    if(!ptr || !*ptr || !maybe_pointer(*ptr)){
        return;
    }

    if(is_out_of_heap((void*) *ptr)){
        return;
    }


    block_t* block = find_block_by_data_pointer((void*) *ptr);

    if(!block){
        return;
    }

    if(!block -> marked){
        block -> marked = true;
        GC_LOG_COLLECTOR("Marked block:");
        GC_INSPECT_BLOCK_COLLECTOR(block);
        mark_contents(block);
    }
}




/** Scans a range of pointers calling try_mark() on each candidate
  * @param start of the range
  * @param end of the range
*/
static void scan_range(void* start, void* end) {
    for (uintptr_t* p = start; p < (uintptr_t*)end; p++) {
        try_mark(p);
    }
}




/** Scans the payload of a block searching for pointers to other blocks
  * @param block to scan
*/
static void mark_contents(const block_t* block){
    uintptr_t* start = (uintptr_t*)(block + 1);
    uintptr_t* end = (uintptr_t*)((char*)(block + 1) + block->size);
    scan_range(start, end);
}



///Performs the full mark phase scanning stack, heap, registers and .data segment
static void gc_mark(void){
    GC_LOG_COLLECTOR("------ MARK PHARSE STARTED ------");
    //stack scanning
    void* stack_top = __builtin_frame_address(0);

    uintptr_t* start = (uintptr_t*)stack_top;
    uintptr_t* end   = (uintptr_t*)stack_bottom;

    if (start > end) {
        uintptr_t* tmp = start;
        start = end;
        end = tmp;
    }

    scan_range(start, end);

    //register scanning

    jmp_buf env;
    setjmp(env); //forces the os to write all caller register data into env
    uintptr_t* reg = (uintptr_t*)env;
    uintptr_t* reg_end = (uintptr_t*)((char*)env + sizeof(env));

    scan_range(reg, reg_end);

    // globals (.data + .bss scanning)
    scan_range(&__data_start, &_end);

    GC_LOG_COLLECTOR("------MARK PHASE ENDED------\n");

}

///Perform the sweep phase, clearing non marked blocks
static void gc_sweep(void){
    GC_LOG_COLLECTOR("------ SWEEP PHASE STARTED ------");
    block_t* current = heap_head; 
    while(current){
        if(!current -> free && !current -> marked){

            if(current -> has_finalizer && !current -> has_finalized){
                gc_call_finalizer(current);
            }
            else{
                current -> marked = false;
                current -> free = true;

                GC_LOG_COLLECTOR("SWEEPING BLOCK:");
                GC_INSPECT_BLOCK_COLLECTOR(current);

                block_t* to_free = current;
                
                while(current && current -> free) current = current -> next;

                gc_free_no_sanitize(to_free);
                continue;
            }
            
        }
        current -> marked = false;
        current = current -> next;
    }
    GC_LOG_COLLECTOR("------SWEEP PHASE ENDED------\n");
}



// --------------- FINALIZER --------------- 

// --------------- FINALIZER PUBLIC ---------------  

/** Binds a function to a heap block to be called the first time it is about to be swept
  * Each finalizer can only run once, if you resurrect an object, the second one will not run its finalizer
  * @param ptr to bind a function, needs to be the exact pointer
  * @param fn to bind to the blocks, needs to take a void* as arg because it will be called passing the block's address
  * @return true if operation was successful, false if no block was found or an error occured
  * Activate gc_debug to show more details
*/
bool gc_add_finalizer(void* ptr, gc_finalizer_t fn) {
    if(!ptr || !fn){
        GC_LOG_ERROR("Invald arguments in function: 'add_finalizer(ptr, func(void*))'");
        return false;
    }

    block_t* block = find_block_by_data_pointer(ptr);
    if(!block){
        GC_LOG_ERROR("No block found to bind a finalizer in function: 'gc_add_finalizer'");
        return false;
    } 

    if(block -> has_finalizer){
        GC_LOG_FINALIZER("Tried to add a finalizer of pointer that already had one in function: 'gc_add_finalizer'");
    }

    finalizer_entry_t* e = malloc(sizeof(finalizer_entry_t));
    if(!e){
        GC_LOG_ERROR("STD malloc failed in function: 'gc_add_finalizer'");
        return false;
    } 
    
    block -> has_finalizer = true;

    e -> ptr = block;
    e -> fn = fn;

    e->next = finalizers_head;
    finalizers_head = e;

    return true;
}

/** Adds a finalizer that does nothing to the block
  * \n
  * Can be useful for debugging when is a finalizer called or if it fails
  * GC_debug must be active and >= PEDANTIC in order to see something
  * @param ptr of the block
  * @return true if no error happened
*/ 
bool gc_add_dummy_finalizer(void* ptr) {
    return gc_add_finalizer(ptr, dummy_finalizer);
}

// --------------- FINALIZER PRIVATE --------------- 

static void gc_print_finalizers(void){
    for(finalizer_entry_t* curr = finalizers_head; curr; curr = curr -> next){
        
        GC_LOG_FINALIZER("Found Finalizer within:");
        GC_INSPECT_BLOCK_FINALIZER(curr -> ptr);
        
    }
}


static void dummy_finalizer(void* ptr){
    GC_LOG_FINALIZER("Dummy finalizer called from ptr: %p", ptr);
}



/** Calls the finalizer corrisponding to the given ptr 
  * @param block to call the finalizer from
  * @return true if function call is successfull, false if no finalizer is found or something goes wrong
*/
static bool gc_call_finalizer(block_t* block){
    for(finalizer_entry_t* curr = finalizers_head; curr; curr = curr -> next){
        if(curr -> ptr == block){

            GC_LOG_FINALIZER("Calling finalizer on:");
            GC_INSPECT_BLOCK_FINALIZER(block);

            curr -> fn((void*)(block + 1));
            block -> has_finalized = true;
            return true;
        }
    }
    return false;
}


/** Removes a finalizer from the list, should be called when freeing an object that is bound to a finalizer
  * @param ptr bound
  * @return true if the operation was successful
*/
static bool gc_remove_finalizer(block_t* block){
    if(!finalizers_head) return false;

    if(finalizers_head -> ptr == block){
        finalizer_entry_t* new_head = finalizers_head -> next;
        free(finalizers_head);
        finalizers_head = new_head;
        
        GC_LOG_FINALIZER("Removing finalizer from:");
        GC_INSPECT_BLOCK_FINALIZER(block);
        
        return true;
    }
    finalizer_entry_t* curr = finalizers_head;
    while(curr -> next){
        if(curr -> next -> ptr == block){
            finalizer_entry_t* tmp = curr -> next;
            curr -> next = curr -> next -> next;
            free(tmp);
            
            GC_LOG_FINALIZER("Removing Finalizer from:");
            GC_INSPECT_BLOCK_FINALIZER(block); 
            
            return true;
        }
        curr = curr -> next;
    }
    return false;
}

static bool gc_realloc_finalizer(block_t* old, block_t* new){
    for(finalizer_entry_t* curr = finalizers_head; curr; curr = curr -> next){
        if(curr -> ptr == old){

            GC_LOG_FINALIZER("Relocating finalizer successfully");
            
            curr -> ptr = new;
            return true;
        }
    }
    return false;
}

