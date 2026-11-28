#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <string.h> 
#include <sys/stat.h>
#include <dirent.h>
#include <sys/types.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <stdint.h>


#define ALIGNMENT 8
#define ALIGN(size) (((size) + (ALIGNMENT - 1)) & ~(ALIGNMENT - 1)) 
#define MIN_BLOCK_SIZE (sizeof(block_mem_t) + sizeof(free_links_t))


				//prev and next only if block are free
   
typedef struct block_mem {	// meta (32 bytes)	
	size_t size; 		// 8 bytes 	(malloc(64) + 24)	bool is_free masked, PREV_INUSE optionally
} __attribute__((aligned(16))) block_mem_t; // struct mem + allocated (sbrk() / mmap()), 
/* sbrk - heap movement via proc_struct->brk (block splitting), < MMAP_TRESHOLD (128 KB), % 4096 AND % 8 for all malloc's  
   mmap - indep mem region in random ram space, flags: MAP_ANONYMOUS (no open(), simple mem request), MAP_PRIVATE, >= MMAP_TRESHOLD
*/

typedef struct free_links {
	block_mem_t* next;
	block_mem_t* prev;
} free_links_t; 

bool bitted = false;

block_mem_t* free_list_head = NULL; 

static uint8_t* heap_start = NULL;

static inline free_links_t* get_links(block_mem_t* block) {
	return (free_links_t*)(block + 1);
}

free_links_t* np;

size_t get_size(block_mem_t *block) {
	return block->size & ~0x1ULL; // lowest bit clear with 11110 mask
}

int is_allocated(block_mem_t* block) {
	return block->size & 1;	      // last bit read
}

static inline size_t max_size(size_t a, size_t b ) { 	// aligned size, sizeof(free_links_t)
	return (a > b) ? a : b;
}

static inline void make_free(block_mem_t** bmt) {
	(*bmt)->size = (*bmt)->size & ~1ULL;
}

static inline void make_allocated(block_mem_t** bmt) {
	(*bmt)->size = (*bmt)->size | 1ULL;
}
	
block_mem_t* free_block_finder(size_t required_size) { 
	if (free_list_head == NULL) return NULL;
	block_mem_t** curr = &free_list_head;			

	while (*curr != NULL) {     // what if only one block exists  
		if (get_size(*curr) >= required_size) {
			block_mem_t* found = *curr;
			np = get_links(found);
			return found;	
		}
		np = get_links(*curr);
		curr = &(np->next);
	}
	return NULL;
}


void myfree(void* ptr) {  // only freeded blocks or blocks after splitting
	if (ptr == NULL) return;
    if (!is_allocated((block_mem_t*)ptr - 1)) {
            fprintf(stderr, "double free detected\n");
            exit(1);
    }

	block_mem_t* bmt_ptr = (block_mem_t*)ptr - 1;
	np = get_links(bmt_ptr);
	np->next = free_list_head;
	np->prev = NULL;

	if (free_list_head != NULL) {
		np = get_links(free_list_head);
		np->prev = bmt_ptr;
	} 
	 
	free_list_head = bmt_ptr; 	// TO EARLY? SECOND STEP
	//if (bitted)
	//fprintf(stderr, "FREE_LIST_HEAD SIZE CHECK: %zu", get_size(free_list_head));

	size_t block_size = get_size(bmt_ptr);
	uint8_t* next_addr = (uint8_t*)bmt_ptr + block_size;
	uint8_t* program_break_p = (uint8_t*)sbrk(0);
	fprintf(stderr, "block address: %p, next_addr: %p, sbrk break point: %p\n\n", (void*)bmt_ptr, (void*)next_addr, (void*)program_break_p); 

	int free_checker = 0; 		// 1 only left is free, 2 only right, 3 all 
	np = get_links(bmt_ptr);
	block_mem_t* next_block;
	block_mem_t* prev_block;

	
	if (np->next != NULL) { 
		if ((uint8_t*)bmt_ptr > heap_start) { // check left
			next_block = (block_mem_t*) ((char*)bmt_ptr - get_size(np->next));
			if (!is_allocated(next_block)) {
				free_checker = 1;
			}
		}
		
		if (next_addr < program_break_p) { // check right
			prev_block = (block_mem_t*) ((char*)bmt_ptr + get_size(bmt_ptr));
				if (!is_allocated(prev_block)) {
				if (free_checker == 1) {
				free_checker = 3; 
				} else {
				free_checker = 2;
				}
			}
		}
	}

    if (free_checker && !bitted) {
		fprintf(stderr, "MERGING\n");  
		switch(free_checker) {				// NO FREE LIST HEAD CHANGING IN CASES! FIRST STEP
			case 1:	// left
				next_block->size += bmt_ptr->size;
				fprintf(stderr, "case 1: size check: %zu\n",get_size(next_block));
                break;
            case 2: // right
                bmt_ptr->size += prev_block->size;         
				fprintf(stderr, "case 2: size check: %zu\n", get_size(bmt_ptr));
               break; 
            case 3:
                bmt_ptr->size += (prev_block->size + next_block->size);         // right
                break;
            }
     }

     make_free(&bmt_ptr);
     
}



void* myalloc(size_t size) {
	if (size == 0) return NULL;
	size_t asize = max_size(ALIGN(size), sizeof(free_links_t));

	//check Explicit Free List, exists - no sbrk, reuse free block (full or part), sbrk(increment) or mmap if no free blocks AND smaller size 
	block_mem_t* free_block = free_block_finder(asize);
	if (free_block != NULL) {
		fprintf(stderr, "REUSE BLOCK WITH %zu SIZE\n", get_size(free_block));
	}
	block_mem_t* bitted_part = NULL;

	if (free_block == NULL) {
		if (asize < 128 * 1024) {
			// reuse if there free block + sbrk
						
		

			//

			if (heap_start == NULL) { // one call
				void* cur_brk_point = sbrk(0);
				if (cur_brk_point == (void*)-1) {
				return NULL;
				}
				heap_start = cur_brk_point;
			}
			block_mem_t* ptr = sbrk(sizeof(block_mem_t) + asize); // always memory for links
			if (ptr == (void*)-1) {
					perror("sbrk allocate");
				return NULL;
			}
			fprintf(stderr, "sbrk(0) check after MALLOC: %p\n", sbrk(0));
			ptr->size = asize + sizeof(block_mem_t);
			make_allocated(&ptr); 
			return (void*)(ptr + 1);


		} else {
			long raw_page_size = sysconf(_SC_PAGESIZE);
			if (raw_page_size <= 0) {
				perror("sysconf");
				return NULL;
			}	
			size_t mem_page_size = (size_t)(raw_page_size);
			size_t map_len = ((asize + (mem_page_size - 1)) / mem_page_size) * mem_page_size;

			block_mem_t *addr = mmap(
				NULL, // OS prefer address
				map_len,
				PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS,
				-1, // for anon flag, no file dis
				0 
			);
			
			if (addr == MAP_FAILED) {
				perror("mmap");
				return NULL;
			}

			addr->size = asize + sizeof(block_mem_t);
			make_allocated(&addr); 
			return (void*)(addr + 1); 
		}
	} else { 
		size_t free_size = get_size(free_block);
		size_t needed_total = asize + sizeof(block_mem_t); 
		if (needed_total == get_size(free_block)) { // REUSE ALGHORITHM
			fprintf(stderr, "SAME SIZE REUSE\n");
            make_allocated(&free_block);
			return (void*)(free_block + 1); 
		} else if (needed_total <= free_size && (free_size - needed_total) >= MIN_BLOCK_SIZE) { //  needed_total for free_block  | remander for new block
   			// printf("%zu < (%zu - %zu))\n", asize, free_block->size, MIN_BLOCK_SIZE);
			fprintf(stderr, "bitting\n");
			// free_list_head - bitted part

			bitted = true;
	
			size_t left_size = free_size - (asize + sizeof(block_mem_t)); 
			bitted_part = (block_mem_t*)((char*)free_block + (asize + MIN_BLOCK_SIZE));     // BEFORE BP OUR AFTER FREE
			bitted_part->size = left_size;
			fprintf(stderr, "BITTED_PART->SIZE CHECK: %zu\n", get_size(bitted_part));
			//  LOCAL FREE 

			myfree(bitted_part);
			np = get_links(free_list_head);   
			np->prev = bitted_part;		
			free_list_head = bitted_part;
			free_block->size = asize + sizeof(block_mem_t);
			make_allocated(&free_block);
			return (void*)(free_block + 1); 
		} 
		else if (needed_total <= free_size) { //  <= 32 bytes, < anyway full block because next/prev 
			// free block full for memory call
			np = get_links(free_block);
			
			if (np->next != NULL) {
				get_links(np->next)->prev = np->prev;
				get_links(np->prev)->next = np->next;
			}
		  
			make_allocated(&free_block);
			return (void*)(free_block + 1);
		} 
	}
	printf("%zu < (%zu - %zu))\n", asize, free_block->size, MIN_BLOCK_SIZE);
	fprintf(stderr, "FREE BLOCK SIZE: %zu\n", free_block->size); 
	return NULL; //probably
}


int main(/*int argc, char* argv[]*/) {

	size_t size = 10;
	char* test = myalloc(size); 	
	if (test != NULL) {
		block_mem_t* memtest = (block_mem_t*)test - 1;
		printf("RAZMER: %zu\n", get_size(memtest));
	} else {
		printf("HUINYA\n");
	}
	
	myfree(test);
	
	printf("FIRST STEP IS OK\n");

	size = 5;
	test = myalloc(size);
	if (test != NULL) {
		block_mem_t* memtest = (block_mem_t*)test - 1;
		printf("RAZMER: %zu\n", get_size(memtest)); 
	}else {
		printf("HUINYA\n");
	}
	
	myfree(test);
	printf("SECOND STEP IS OK\n");

	size_t size1 = 5;
	size_t size2 = 2;	

	char* test1 = myalloc(size1); //reuse old block 32 bytes
	if (test1 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test1 - 1;
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	char* test2 = myalloc(size2);  // how he reused if there are no free blocks 
	if (test2 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test2 - 1;
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	myfree(test2);  // OK 
	myfree(test1);	// Double free...
	// Free block size 64 - true

	printf("THIRD STEP IS OK\n"); 
	
	size_t size3 = 14;	// 16 bytes - reuse old 64 bytes block 
	size_t size4 = 24;	
	size_t size5 = 32;

	//block_mem_t* free_block = free_block_finder(5); 
	//fprintf(stderr, "RAZMER FRI BLOCKA: %zu\n", get_size(free_block));	

	char* test3 = myalloc(size3); // 64b block was find, bitted to 32
	if (test3 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test3 - 1; // reuse - true
		printf("RAZMER test3: %zu\n", get_size(memtest)); // REUSED 64 BLOCK,  bititng->NEW BLOCK IN LIST
	}	

	//  
	/* TESTING ALL BLOCKS AND THEIR SIZE:
	block_mem_t** curr = &free_list_head;	
	int bc = 1;
	fprintf(stderr, "FREE LIST HEAD SIZE: %zu\n", get_size(free_list_head));	
	while (*curr != NULL) {
		fprintf(stderr, "bc number %d size: %zu\n", bc, get_size(*curr));  
		np = get_links(*curr);
		curr = &(np->next);
		bc++;
	}

	*/ 

	char* test4 = myalloc(size4); //something wrong 
	if (test4 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test4 - 1;
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	char* test5 = myalloc(size5); 
	if (test5 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test5 - 1;
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	//free_block = free_block_finder(5); 
	//fprintf(stderr, "RAZMER FRI BLOCKA: %zu\n", get_size(free_block));

	myfree(test2); 
	myfree(test1); 
	myfree(test3);

	fprintf(stderr, "4th step is ok!!\n");


}
	
