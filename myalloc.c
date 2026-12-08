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


#define FREE_MASK   ((size_t)0x1)
#define SIZE_MASK   (~(size_t)0x7)     // last 3 bits to 000
#define FLAG_MAPPED ((size_t)0x2)          

#define ALIGNMENT 8
#define ALIGN(size) (((size) + (ALIGNMENT - 1)) & ~(ALIGNMENT - 1)) 
#define MIN_BLOCK_SIZE (sizeof(block_mem_t) + sizeof(free_links_t))


   
typedef struct block_mem {	// meta 16 bytes
	size_t size; 		// bool is_free masked 0x1, IS_MAPPED - for calloc 0x2,  
    size_t next_size;   // bool is_free masked 0x1          
} __attribute__((aligned(16))) block_mem_t;  

typedef struct free_links {
	block_mem_t* next;  // next leads to start
	block_mem_t* prev;
} free_links_t; 

bool heapblock = false; // BAD

block_mem_t* free_list_head = NULL;  

static uint8_t* heap_start = NULL;
static uint8_t* heap_end = NULL;

free_links_t* np;

void get_address(block_mem_t* block) {
        fprintf(stderr, "ADDRESS: %p\n", (void*)block);
}

size_t get_size(block_mem_t *block) {
	return block->size & SIZE_MASK; 
}

size_t get_next_size(block_mem_t* block) {
    return block->next_size & SIZE_MASK;
}

static inline int is_allocated(const block_mem_t* block) {  
	return (block->size & FREE_MASK) != 0;	
}

static inline int is_next_allocated(const block_mme_t* block) { 
    return (block->next_size & FREE_MASK) != 0;
}

static inline free_links_t* get_links(block_mem_t* block) {
	return (free_links_t*)(block + 1);
}

static inline size_t max_size(size_t a, size_t b ) { 	// aligned size, sizeof(free_links_t)
	return (a > b) ? a : b;
}

static inline void make_free(block_mem_t** bmt) {       // CHANGE ALL block_mem_t** and all funcs calls
	(*bmt)->size = (*bmt)->size & ~1ULL;
}

static inline void make_allocated(block_mem_t** bmt) {
	(*bmt)->size = (*bmt)->size | 1ULL;
}

static inline void make_next_free(block_mem_t** bmt) {
	(*bmt)->prev_size = (*bmt)->size & ~1ULL;
}

static inline void make_next_allocated(block_mem_t** bmt) {
	(*bmt)->prev_size = (*bmt)->size | 1ULL;
}

statinc inline int is_mapped(const block_mem_t* bmt) {  // for calloc
    return (bmt->size & FLAG_MAPPED) != 0;
}

static inline void make_mapped(const block_mem_t* bmt) {
    bmt->size |= FLAG_MAPPED;
}

static inline void make_unmapped(const block_mem_t* bmt) {
    bmt->size &= ~FLAG_MAPPED;
}



block_mem_t* free_block_finder(size_t required_size) { 
	if (free_list_head == NULL) return NULL;
	block_mem_t** curr = &free_list_head;

    uint8_t* heap_end = sbrk(0);
    block_mem_t* heap_block = NULL;

	while (*curr != NULL) {
        if ((uint8_t*)(*curr) + get_size(*curr) == heap_end) { 
            heap_block = *curr;
        }
		if (get_size(*curr) >= required_size) {
			block_mem_t* found = *curr;
			np = get_links(found);
            if (np->next == NULL) {
                free_list_head = NULL;
            } else {
               free_links_t* npn = get_links(np->next);
               free_links_t* ppn = get_links(np->prev);
               npn->prev = np->prev;
               ppn->next = np->next;
            }
			return found;	
		}
		np = get_links(*curr);
		curr = &(np->next);
	}

    if (heap_block != NULL) { 
        heapblock = true;
        np = get_links(heap_block);
        if (np->next == NULL) {
            free_list_head = NULL;
        } else {
            free_links_t* npn = get_links(np->next);
            npn->prev = NULL;
        }
        return heap_block;
    } else {
        return NULL;
    }    
}

void myfree(void* ptr) {  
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
	} // OK 

	size_t block_size = get_size(bmt_ptr);
	uint8_t* next_addr = (uint8_t*)bmt_ptr + block_size;
	uint8_t* program_break_p = (uint8_t*)sbrk(0);
	fprintf(stderr, "block address: %p, next_addr: %p, sbrk break point: %p\n\n", (void*)bmt_ptr, (void*)next_addr, (void*)program_break_p); 

	int free_checker = 0; 		// 1 only left is free, 2 only right, 3 all 

    if (next_addr != program_break_p) { // right                     
        if (!is_allocated((block_mem_t*)next_addr) {
            free_checker = 1; 
        }   
    }
    
    if ((uint8_t*)bmt_ptr > heap_start) {
        if (!is_next_allocated(bmt_ptr)) {
            if (free_checker = 1) {
                free_checker = 3; // left, right
            } else {
                free_checker = 2; // left
            }
        }
    }

    if (free_checker) {
		fprintf(stderr, "MERGING\n");
        size_t total = 0;

		switch(free_checker) {				
			case 1:	// left
                block_mem_t* next_block = (uint8_t*)bmt_ptr - get_next_size(bmt_ptr);             
                next_block->size += get_size(bmt_ptr);
				fprintf(stderr, "case 1: size check: %zu\n", get_size(next_block));
                (block_mem_t*)next_addr->next_size = get_size(next_block);
                make_next_free((block_mem_t**)((uint8_t*)next_block + get_size(next_block))); 
                make_free(&next_block);
                free_list_head = next_block;
                break;
            case 2: // right
                block_mem_t* prev_block = (uint8_t*)bmt_ptr + get_size(bmt_ptr);
                bmt_ptr->size += get_size(prev_block);
				fprintf(stderr, "case 2: size check: %zu\n", get_size(bmt_ptr));
                if (next_addr != program_break_p) {
                    (block_mem_t*)next_addr->next_size = get_size(bmt_ptr);
                    make_next_free((block_mem_t**)((uint8_t*)bmt_ptr + get_size(bmt_ptr)));
                }
                make_free(&bmt_ptr); 
                free_list_head = bmt_ptr;
                break; 
            case 3:
                block_mem_t* next_block = (uint8_t*)bmt_ptr - get_next_size(bmt_ptr);
                next_block->size += (get_size(bmt_ptr) + get_size(next_block));
				fprintf(stderr, "case 3: before merging: %zu, after size check: %zu, next block size: %zu , prev block size: %zu\n", test, bbs, nbs, pbs);
                if (next_addr != program_break_p) {
                    (block_mem_t*)next_addr->next_size = get_size(next_block); 
                    make_next_free((block_mem_t**)((uint8_t*)next_block + get_size(next_block))); 
                }
                make_free(&next_block);
                free_list_head = next_block;
                break;
            }
     } else {
            if (next_addr != program_break_p) {
                (block_mem_t*)next_addr->next_size = get_size(bmt_ptr); 
                make_next_free((block_mem_t**)((uint8_t*)bmt_ptr + get_size(bmt_ptr))); 
            }
            make_free(&bmt_ptr);  // for right 
     }
     
}



void* myalloc(size_t size) {
	if (size == 0) return NULL;
	size_t asize = max_size(ALIGN(size), sizeof(free_links_t));

	block_mem_t* free_block = free_block_finder(asize + sizeof(block_mem_t)); // ? + sizeof(block_mem_t)? BLOCK SIZE IS FULL ALIGNED 16  + PAYLOAD
	if (free_block != NULL) {
		fprintf(stderr, "REUSE BLOCK WITH %zu SIZE\n", get_size(free_block));
        
        make_allocated(&free_block); 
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
            make_mapped(addr); // reset flag after free? probably, check all blocks in myfree with is_mapped? or always reset without checking
			return (void*)(addr + 1); 
		}
	} else {
        heap_end = sbrk(0);
		size_t needed_total = asize + sizeof(block_mem_t); // min 16 for asize
        if (heapblock) {
            heapblock = false;
            size_t sbrk_size = needed_total - get_size(free_block); // negative value
            block_mem_t* ptr = sbrk(sbrk_size); 
            if (ptr == (void*)-1) {
                perror("sbrk allocate");
                return NULL;
            }
                fprintf(stderr, "sbrk(0) check after MALLOC + LAST_FREE_BLOCK: %p\n", sbrk(0));
                ptr->size = needed_total; 
                make_allocated(&ptr);
                return (void*)(ptr + 1);
         }

		size_t free_size = get_size(free_block);

		if (needed_total == free_size) { // REUSE ALGHORITHM
			fprintf(stderr, "SAME SIZE REUSE\n"); 
            fprintf(stderr, "free_size: %zu, needed_total: %zu\n", free_size, needed_total);
			return (void*)(free_block + 1); 
		} else if (needed_total <= free_size && (free_size - needed_total) >= MIN_BLOCK_SIZE) { //  needed_total for free_block  | remander for new block .... called MEMORY + block_size
			fprintf(stderr, "bitting\n");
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

	return NULL; 
}


void* calloc(size_t nbel, size_t size) {   // nbel - number of elements, size - sizeof(one nbel) 

      if (nbel * size > SIZE_MAX) {
            fprintf(stderr, "calloc: size overflow\n");
            return NULL;
      } else if (nbel > 0 && (size > (SIZE_MAX/nbel)))  {  
            fprintf(stderr, "calloc: size > max size of one element\n"); 
            return NULL;
      }

      size_t total = nbel * size;
      void* ptr = myalloc(total);

      if (is_mapped((block_mem_t*)ptr) {
            return ptr;
      } else {      
            memset(ptr, 0, size);
            return ptr;
      }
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
	
	size_t size3 = 14;	 
	size_t size4 = 24;	
	size_t size5 = 32;

	char* test3 = myalloc(size3); // 64b block was find, bitted to 32
	if (test3 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test3 - 1; // reuse - true
		printf("RAZMER test3: %zu\n", get_size(memtest)); 
	}   	


	char* test4 = myalloc(size4);   
	if (test4 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test4 - 1;
		printf("RAZMER test4: %zu\n", get_size(memtest));
	} 

	char* test5 = myalloc(size5); 
	if (test5 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test5 - 1;
        get_address(memtest);
		printf("RAZMER test5: %zu\n", get_size(memtest));
	} 

	myfree(test5);  
	myfree(test4); 
	myfree(test3); 

	fprintf(stderr, "4th step is ok!!\n");

    size_t a = 180000;
    size_t c = 190290;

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





