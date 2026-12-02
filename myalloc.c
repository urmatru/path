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

block_mem_t* free_list_head = NULL; // LAST ADDED BLOCK 

static uint8_t* heap_start = NULL;
static uint8_t* heap_end = NULL;

static inline free_links_t* get_links(block_mem_t* block) {
	return (free_links_t*)(block + 1);
}

free_links_t* np;

void get_address(block_mem_t* block) {
        fprintf(stderr, "ADDRESS: %p\n", (void*)block);
}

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

	while (*curr != NULL) {      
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
			next_block = (block_mem_t*) ((char*)bmt_ptr - get_size(np->next)); // ???? IT IS ALLOCATED, KEY PROB HERE 
            get_address(next_block); // NEXT LEAD TO OLD NON-ACTUAL ADDRESS?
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

    if (free_checker && !bitted) { // bitted = no right/left
		fprintf(stderr, "MERGING\n");
        size_t nbs = 0, pbs = 0, bbs = 0;
        size_t total = 0;

		switch(free_checker) {				
			case 1:	// left
                nbs = get_size(next_block);
                bbs = get_size(bmt_ptr);
                total = nbs + bbs;   
                next_block->size = total; // or mask 
				fprintf(stderr, "case 1: size check: %zu\n", get_size(next_block));
                free_list_head = next_block;
                break;
            case 2: // right
                pbs = get_size(prev_block);
                bbs = get_size(bmt_ptr);
                total = pbs + bbs;
                bmt_ptr->size = total;
				fprintf(stderr, "case 2: size check: %zu\n", get_size(bmt_ptr));
                make_free(&bmt_ptr);
                free_list_head = bmt_ptr;
                break; 
            case 3:
                pbs = get_size(prev_block);
                bbs = get_size(bmt_ptr);
                nbs = get_size(next_block);
                total = nbs + bbs + pbs;
                size_t test = get_size(next_block);
                next_block->size = total;
				fprintf(stderr, "case 3: before merging: %zu, after size check: %zu, next block size: %zu , prev block size: %zu\n", test, bbs, nbs, pbs);
                make_free(&bmt_ptr);
                free_list_head = next_block;
                break;
            }
     } else {
            free_list_head = bmt_ptr;
            make_free(&bmt_ptr);
     }
     
}



void* myalloc(size_t size) {
	if (size == 0) return NULL;
	size_t asize = max_size(ALIGN(size), sizeof(free_links_t));

	//check Explicit Free List, exists - no sbrk, reuse free block (full or part), sbrk(increment) or mmap if no free blocks AND smaller size 
	block_mem_t* free_block = free_block_finder(asize + sizeof(block_mem_t)); // ? + sizeof(block_mem_t)? BLOCK SIZE IS FULL ALIGNED 16  + PAYLOAD
	if (free_block != NULL) {
		fprintf(stderr, "REUSE BLOCK WITH %zu SIZE\n", get_size(free_block)); // ITS STILL IN FREE_HEAD_LIST EVEN IT IS NOT FREE, WHEN WE REUSE WE SHOULD UPDATE HEAD_LIST PROBABLY
        //get_address(free_block);
        make_allocated(&free_block); // ....? THE KEY? ALLOCATED BUT FREE MAKES IT DOUBLE FREE...

        if (!is_allocated(free_block)) { 
        fprintf(stderr, "NAXUI IDI\n");
        exit(1);
        } else {
            fprintf(stderr, "WE REUSE ALLOCATED BLOCK WITH ADDRESS");
            get_address(free_block);
        }
	}

	block_mem_t* bitted_part = NULL;

	if (free_block == NULL) {
		if (asize < 128 * 1024) {
			if (heap_start == NULL) { 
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
			fprintf(stderr, "PLUS asize: %zu,  sbrk(0) check after MALLOC: %p\n", sizeof(block_mem_t) + asize, sbrk(0));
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
        heap_end = sbrk(0);
		size_t needed_total = asize + sizeof(block_mem_t); // min 16 for asize
       
            if ((uint8_t*)(free_block) + get_size(free_block) == heap_end) {
                if (get_size(free_block) < needed_total) {
                    size_t sbrk_size = needed_total - get_size(free_block); // negative value
                    block_mem_t* ptr = sbrk(sbrk_size); 
                    if (ptr == (void*)-1) {
                            perror("sbrk allocate");
                            return NULL;
                    }
                    fprintf(stderr, "sbrk(0) check after MALLOC + LAST_FREE_BLOCK: %p\n", sbrk(0));
                    ptr->size = sbrk_size + sizeof(block_mem_t);
                    make_allocated(&ptr);
                    return (void*)(ptr + 1);
                }
            }
        



        np = get_links(free_block); 
        if (free_list_head == free_block) { 
            free_list_head = np->next;
        } else {
            free_links_t* np2 = get_links(np->next);
            get_links(np2->next)->prev = np2->prev;
            get_links(np2->prev)->next = np2->next;
        } 
		size_t free_size = get_size(free_block);
		//size_t needed_total = asize + sizeof(block_mem_t); // min 16 for asize

		if (needed_total == free_size) { // REUSE ALGHORITHM
			fprintf(stderr, "SAME SIZE REUSE\n"); 
            fprintf(stderr, "free_size: %zu, needed_total: %zu\n", free_size, needed_total);
			return (void*)(free_block + 1); 
		} else if (needed_total <= free_size && (free_size - needed_total) >= MIN_BLOCK_SIZE) { //  needed_total for free_block  | remander for new block .... called MEMORY + block_size
			fprintf(stderr, "bitting\n");
			bitted = true;
			size_t left_size = free_size - (asize + sizeof(block_mem_t)); 
			bitted_part = (block_mem_t*)((char*)free_block + (asize + MIN_BLOCK_SIZE));  
			bitted_part->size = left_size;
			fprintf(stderr, "BITTED_PART->SIZE CHECK: %zu\n", get_size(bitted_part));
			myfree(bitted_part);
			free_block->size = asize + sizeof(block_mem_t);
			return (void*)(free_block + 1);  
		} else if (needed_total == MIN_BLOCK_SIZE || (free_size == MIN_BLOCK_SIZE)) {
			return (void*)(free_block + 1); 
        }
	}

	printf("%zu < (%zu - %zu))\n", asize, get_size(free_block), MIN_BLOCK_SIZE);
	fprintf(stderr, "FREE BLOCK SIZE: %zu\n", get_size(free_block)); 
	return NULL; //probably
}


int main(/*int argc, char* argv[]*/) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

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
	printf("SECOND STEP IS OK\n"); // one free block

	size_t size1 = 5;
	size_t size2 = 2;	

	char* test1 = myalloc(size1); 
	if (test1 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test1 - 1;
        get_address(memtest);
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	char* test2 = myalloc(size2);  
	if (test2 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test2 - 1;
        get_address(memtest);
		printf("RAZMER: %zu\n", get_size(memtest));
	}

	myfree(test1);   
	myfree(test2);


	printf("THIRD STEP IS OK\n"); 
	
	size_t size3 = 14;	// 16 bytes - reuse old 64 bytes block 
	size_t size4 = 24;	
	size_t size5 = 32;

	char* test3 = myalloc(size3); // 64b block was find, bitted to 32
	if (test3 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test3 - 1; // reuse - true
		printf("RAZMER test3: %zu\n", get_size(memtest)); 
	}   	


	char* test4 = myalloc(size4); // one free block, 1 allocated, 32 and 32  
	if (test4 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test4 - 1;
		printf("RAZMER test4: %zu\n", get_size(memtest)); // LAST CHECK BRK POINT - BLOCK START 48 SIZE NOT 32? TOO BIG
	} 

	char* test5 = myalloc(size5); // TWO ALLOCATED BLOCKS BEFORE, NEW MEMORY CALL, GOOD 
	if (test5 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test5 - 1;
        get_address(memtest);
		printf("RAZMER test5: %zu\n", get_size(memtest));
	}

	myfree(test5);  
	myfree(test4); 
	myfree(test3);

	fprintf(stderr, "4th step is ok!!\n");

    size_t a = 30;
    size_t c = 60;

    char* test6 = myalloc(a);
    myfree(test6);
    char* test7 = myalloc(c);
    myfree(test7);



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





