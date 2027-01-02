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
    size_t next_size;   // bool is_free masked 0x1, is free mask 0 by default? in sbrk          
} __attribute__((aligned(16))) block_mem_t;  

typedef struct free_links {
	block_mem_t* next;  // next leads to start
	block_mem_t* prev;
} free_links_t; 

block_mem_t* free_list_head = NULL;  

static uint8_t* heap_start = NULL;
static uint8_t* heap_end = NULL;
static block_mem_t* heap_block = NULL;

free_links_t* np;
free_links_t* np2;

void get_address(block_mem_t* block) {
        fprintf(stderr, "ADDRESS: %p\n", (void*)block);
}

void get_void_address(void* ptr) {
        fprintf(stderr, "ADDRESS: %p\n", ptr);
}

size_t get_size(block_mem_t *block) {
	return block->size & SIZE_MASK;             // ignores mask
}

size_t get_next_size(block_mem_t* block) {
    return block->next_size & SIZE_MASK;
}

static inline int is_allocated(const block_mem_t* block) {  
	return (block->size & FREE_MASK) != 0;	
}

static inline free_links_t* get_links(block_mem_t* block) {
	return (free_links_t*)(block + 1);
}

static inline size_t max_size(size_t a, size_t b ) { 	// aligned size, sizeof(free_links_t)
	return (a > b) ? a : b;
}

static inline void make_free(block_mem_t** bmt) {       // CHANGE ALL block_mem_t** and all funcs calls (late)
	(*bmt)->size = (*bmt)->size & ~1ULL;
}

static inline void make_allocated(block_mem_t* bmt) {
	bmt->size = bmt->size | 1ULL;
}

static inline void make_next_free(block_mem_t* bmt) {  // next
	bmt->next_size = bmt->next_size & ~1ULL;
}

static inline void make_next_allocated(block_mem_t* bmt) {
	bmt->next_size = bmt->next_size | 1ULL;
}

static inline int is_next_allocated(const block_mem_t* block) { 
    return (block->next_size & FREE_MASK) != 0;
}

static inline int is_mapped(const block_mem_t* bmt) {  // for calloc
    return (bmt->size & FLAG_MAPPED) != 0;
}

static inline void make_mapped(block_mem_t* bmt) {
    bmt->size |= FLAG_MAPPED;
}

static inline void make_unmapped(block_mem_t* bmt) {
    bmt->size &= ~FLAG_MAPPED;
}

static inline int is_heap_block_allocated(void) {
    return is_allocated(heap_block);
}

// inline set_size, add_size, merge_size


void* mmap_call_func(size_t asize) {
    long raw_page_size = sysconf(_SC_PAGESIZE);
    if (raw_page_size <= 0) {
        perror("sysconf");
        return NULL;
    }	

    size_t mem_page_size = (size_t)(raw_page_size);
    size_t map_len = (((asize + sizeof(block_mem_t)) + (mem_page_size - 1)) / mem_page_size) * mem_page_size; // для округления, 1 or 4096 = one page, 4097 - two pages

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
    make_allocated(addr);
    make_mapped(addr);
    return (void*)(addr + 1); 
}

block_mem_t* free_block_finder(size_t required_size) {        
	if (free_list_head == NULL) return NULL;
	block_mem_t** curr = &free_list_head;

	while (*curr != NULL) {
        //fprintf(stderr, "$");
        //get_address(*curr);
	    if (get_size(*curr) >= required_size) {
			block_mem_t* found = *curr;
			np = get_links(found);
            if (np->prev == NULL) {
                free_list_head = np->next;
                if (free_list_head != NULL) {
                    get_links(free_list_head)->prev = NULL;
                }
            } else {
               if (np->next != NULL) {
                   free_links_t* npn = get_links(np->next);
                   npn->prev = np->prev;
               }
               free_links_t* ppn = get_links(np->prev);
               ppn->next = np->next;
            }
			return found;	
		}
		np = get_links(*curr);
		curr = &(np->next);
	}
    
    return NULL;
}


void myfree(void* ptr) {
	if (ptr == NULL) return;
    if (!is_allocated((block_mem_t*)ptr - 1)) {
            fprintf(stderr, "double free detected\n");
            exit(1);
    }
    if (is_mapped((block_mem_t*)ptr - 1)) {
            block_mem_t* mapped_ptr = (block_mem_t*)ptr - 1;
            size_t mapped_ptr_size = get_size(mapped_ptr);
            munmap((uint8_t*)mapped_ptr, mapped_ptr_size);
            return;
    }

	block_mem_t* bmt_ptr = (block_mem_t*)ptr - 1; 

	block_mem_t* next_addr = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr));
    uint8_t* program_break_p = (uint8_t*)sbrk(0);
	fprintf(stderr, "block address: %p, next_addr: %p, sbrk break point: %p\n\n", (void*)bmt_ptr, (void*)next_addr, (void*)program_break_p); 

	int free_checker = 0;    

    if ((uint8_t*)next_addr != program_break_p) { // right                     
        get_address(next_addr);
        if (!is_allocated((block_mem_t*)next_addr)) {   
            free_checker = 1; // right
        }   
    }
    
    if ((uint8_t*)bmt_ptr > heap_start) {
        if (!is_next_allocated(bmt_ptr)) {              // полдразумевается что любой блок имеет данные о next блоке включая сайз или только о занятости            
            if (free_checker == 1) {
                free_checker = 3; // left, right
            } else {
                free_checker = 2; // left              
                                                        // бИТ ЗАНЯТОСТИ СТАВИТСЯ ВМЕСТЕ С САЙЗОМ
                                                        // ЛОГИКА ФРИ НОРМАЛЬНАЯ
                                                        // ЕСЛИ ТЕСТ8 РЕШАЕТ ЧТО ТЕСТ7 НЕ ФРИ ЗНАЧИТ ЛИБО НЕ ПОСТАВИЛСЯ БИТ ПРИ ОСВОБОЖДЕНИИ ФРИ
                                                        // ЛИБО БИТ ЗАНЯТОСТИ КАК ТО ПЕРЕЗАПИСАЛСЯ НО ЭТО НЕ МОЖЕТ БЫТЬ
                                                        

            }
        } 
    }

    if (free_checker) {                  
		fprintf(stderr, "MERGING\n");
        block_mem_t* next_block = NULL;
        block_mem_t* prev_block = NULL;

		switch(free_checker) {              				
			case 1:	// right
                prev_block = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr));
                bmt_ptr->size = ((get_size(bmt_ptr) + get_size(prev_block)) & SIZE_MASK) | (bmt_ptr->size & ~SIZE_MASK);
                if ((uint8_t*)bmt_ptr + get_size(bmt_ptr) != program_break_p) {
                      fprintf(stderr, "ERROR IN CASE 1: BMT_PTR + GET_SIZE(BMT_PTR) TOO BIG COMPARED TO PBP!!! EXIT...");
                      exit(1);
                    block_mem_t* end_block = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr)); 
                    end_block->next_size = get_size(bmt_ptr); 
                    make_next_free(end_block);
                }
                if ((uint8_t*)prev_block == (uint8_t*)heap_block)
                heap_block = bmt_ptr;                  

                np = get_links(prev_block);

                if (np->prev != NULL) { // prev_block is not head, get next, change his prev on prev_block->prev, get prev, change prev->next to prev_block->next
                    if (np->next != NULL) {
                        get_links(np->next)->prev = np->prev; 
                    } 
                    np2 = get_links(np->prev);                
                    np2->next = np->next;
                    // non head block removed, relinked
                } else {
                   free_list_head = np->next;
                }

                np = get_links(bmt_ptr);
                if (free_list_head != NULL) {
                    np2 = get_links(free_list_head);
                    np2->prev = bmt_ptr;
                }
                np->next = free_list_head;
                free_list_head = bmt_ptr;
                make_free(&bmt_ptr);

				fprintf(stderr, "case 1: size check: %zu\n", get_size(bmt_ptr));
                break; 
            case 2: // left
                next_block = (block_mem_t*)((uint8_t*)bmt_ptr - get_next_size(bmt_ptr));
                next_block->size = ((get_size(next_block) + get_size(bmt_ptr)) & SIZE_MASK) | (next_block->size & ~SIZE_MASK);
                fprintf(stderr, "next_block->size = ((get_size(next_block)(%zu) + get_size(bmt_ptr)) & SIZE_MASK (%zu)) | (next_block->size & ~SIZE_MASK)\n", get_size(next_block),
                get_size(next_block) & SIZE_MASK);

                if ((uint8_t*)next_addr != program_break_p) {        
                        fprintf(stderr, "ERROR IN CASE 2: NEXT_ADDR TOO BIG COMPARED TO PBP!!! EXIT...");
                        exit(1);
                    next_addr->next_size = get_size(next_block);
                     
                    make_next_free((block_mem_t*)((uint8_t*)next_block + get_size(next_block))); // 0x39?
                }
				fprintf(stderr, "case 2: size check: %zu\n", get_size(next_block));
                break;
            case 3: // both
                next_block = (block_mem_t*)((uint8_t*)bmt_ptr - get_next_size(bmt_ptr));
                prev_block = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr));
                next_block->size = ((get_size(bmt_ptr) + get_size(prev_block) + get_size(next_block)) & SIZE_MASK) | (next_block->size & ~SIZE_MASK);

				fprintf(stderr, "case 3: size check: %zu\n", get_size(next_block));

                next_addr = (block_mem_t*)((uint8_t*)prev_block + get_size(prev_block));
                if ((uint8_t*)next_addr + get_size(next_addr) != program_break_p) {     // если next addr по сути prev block
                    if ((uint8_t*)next_addr > program_break_p) {
                        fprintf(stderr, "ERROR IN CASE 3: NEXT_ADDR TOO BIG COMPARED TO PBP!!! EXIT...");
                        exit(1);
                    }
                    next_addr->next_size = get_size(next_block);  
                    make_next_free(next_addr); 
                }


                np = get_links(prev_block);
                // or maybe one static function

                if (np->prev != NULL) { 
                    if (np->next != NULL) {
                        get_links(np->next)->prev = np->prev; 
                    } 
                    np2 = get_links(np->prev);                
                    np2->next = np->next;
                    // non head block removed, relinked
                } else {
                    if (np->next != NULL) {             
                            np2 = get_links(np->next);
                            np2->prev = bmt_ptr;    
                    }
                    free_list_head = np->next;
                }

                np = get_links(next_block);

                if (np->prev != NULL) { 
                    if (np->next != NULL) {
                        get_links(np->next)->prev = np->prev; 
                    } 
                    np2 = get_links(np->prev);                
                    np2->next = np->next;
                    // non head block removed, relinked
                } else {
                    if (np->next != NULL) {             
                            np2 = get_links(np->next);
                            np2->prev = bmt_ptr;    
                    }
                    free_list_head = np->next;
                }


                np = get_links(next_block);
                if (free_list_head != NULL) {
                    np2 = get_links(free_list_head);
                    np2->prev = next_block;
                }
                np->next = free_list_head;
                free_list_head = next_block;

                break;
         }
            
     } else {
            if ((uint8_t*)next_addr != program_break_p) {   // np if not cases 
                next_addr->next_size = get_size(bmt_ptr);   
                make_next_free(next_addr);  
            }
     make_free(&bmt_ptr);  
     }

    if (!free_checker) {
        if (free_list_head != NULL) {
            np = get_links(free_list_head);
            np->prev = bmt_ptr; 
        } 
            np = get_links(bmt_ptr);
            np->next = free_list_head;
            np->prev = NULL;
            free_list_head = bmt_ptr; 
    } else {
            np = get_links(free_list_head);
            if (free_list_head == NULL){
                fprintf(stderr, "FHD IS NULL"); // how fhd can be zero in any of cases?
            }
            np->prev = NULL;
    }

}



void* myalloc(size_t size) {
	if (size == 0) return NULL;
	size_t asize = max_size(ALIGN(size), sizeof(free_links_t));

	block_mem_t* free_block = free_block_finder(asize + sizeof(block_mem_t)); // ? + sizeof(block_mem_t)? BLOCK SIZE IS FULL ALIGNED 16  + PAYLOAD
	if (free_block != NULL) {
		fprintf(stderr, "REUSE BLOCK WITH %zu SIZE\n", get_size(free_block));
        make_allocated(free_block); 
	} 

	block_mem_t* bitted_part = NULL;
    size_t needed_total = asize + sizeof(block_mem_t); // min 16 for asize

	if (free_block == NULL) {
        if (heap_block != NULL && (asize < 128 * 1024)) {
            if (!is_heap_block_allocated()) {
                if (heap_block == free_list_head) {
                    np = get_links(free_list_head); // or heap_block
                    if (np->next != NULL ) {
                        np2 = get_links(np->next);
                        np2->prev = np->prev;
                    } else {
                        free_list_head = NULL;
                    }
                }
                size_t sbrk_size = needed_total - get_size(heap_block);
                block_mem_t* ptr = sbrk(sbrk_size); 
                if (ptr == (void*)-1) {
                    perror("sbrk allocate");
                    return NULL;
                } 
                    fprintf(stderr, "sbrk(0) check after MALLOC TO HEAP BLOCK: %p\n", sbrk(0));
                    heap_block->size =  ((get_size(heap_block) + sbrk_size) & SIZE_MASK) | (heap_block->size & ~SIZE_MASK); 
                    fprintf(stderr, "TEST\n");
                    make_allocated(heap_block);
                    return (void*)(heap_block + 1); // better than ptr yes?
            }
        }
		if (asize < 128 * 1024) {
			if (heap_start == NULL) { 
				void* cur_brk_point = sbrk(0);
				if (cur_brk_point == (void*)-1) {
				return NULL;
				}
				heap_start = cur_brk_point;
			} 
            
			block_mem_t* ptr = sbrk(sizeof(block_mem_t) + asize);  
			if (ptr == (void*)-1) {
				perror("sbrk allocate");
				return NULL;
			}
            heap_block = ptr;
			fprintf(stderr, "PLUS asize: %zu,  sbrk(0) check after MALLOC: %p\n", sizeof(block_mem_t) + asize, sbrk(0));
			// ptr->size = (asize + sizeof(block_mem_t)) | (ptr->size & ~SIZE_MASK); bad, question is memset + ptr->size = ... or ptr->size = without memset
            memset(ptr, 0, sizeof(block_mem_t));
            ptr->size = asize + sizeof(block_mem_t); // + memset BETTER PROBABLY
            ptr->next_size = 0;
            make_allocated(ptr);
            make_unmapped(ptr);
			return (void*)(ptr + 1);
	    } else {
            void* addr = mmap_call_func(asize);
            return addr;
        }

	 } else {                
        heap_end = sbrk(0);
		size_t free_size = get_size(free_block);

        if (needed_total == free_size) {       
                fprintf(stderr, "SAME SIZE REUSE\n"); 
                fprintf(stderr, "free_size: %zu, needed_total: %zu\n", free_size, needed_total);
                return (void*)(free_block + 1); 
        } else if (free_size - needed_total >= MIN_BLOCK_SIZE) {  
			    fprintf(stderr, "bitting\n");
                size_t left_size = free_size - (asize + sizeof(block_mem_t));
                bitted_part = (block_mem_t*)((char*)free_block + (asize + MIN_BLOCK_SIZE));
                (bitted_part-1)->size = left_size;
                (bitted_part-1)->next_size = asize + sizeof(block_mem_t);
                fprintf(stderr, "BITTED_PART->SIZE CHECK: %zu, AND ASIZE: %zu\n, ", get_size(bitted_part - 1), asize);
                make_next_allocated(bitted_part - 1); 
                make_allocated(bitted_part - 1);
                make_unmapped(bitted_part - 1);
                myfree(bitted_part);
                free_block->size = (asize + sizeof(block_mem_t)) | (free_block->size & ~SIZE_MASK); 
                return (void*)(free_block + 1); 
		 } else if (needed_total == MIN_BLOCK_SIZE || (free_size == MIN_BLOCK_SIZE)) { // min block size return
		    	return (void*)(free_block + 1); 
         } else if (free_size - needed_total < MIN_BLOCK_SIZE) {  
                return (void*)(free_block + 1); 
         } else {
            void* addr = mmap_call_func(asize);
            return addr;
         }
	}

	return NULL; 
}


void* mycalloc(size_t nbel, size_t size) {   // nbel - number of elements, size - sizeof(one nbel) 
      
      if (nbel * size > SIZE_MAX) { // can't be > 
            fprintf(stderr, "calloc: size overflow\n");
            return NULL;
      }

      if (nbel > 0 && size > SIZE_MAX/nbel)  {  
            fprintf(stderr, "calloc: size overflow, size > max size of one element\n"); 
            return NULL;
      }

      size_t total = nbel * size;
      void* ptr = myalloc(total);
      if (ptr == NULL) { 
          return NULL; 
      }

      memset(ptr, 0, total); 
      return ptr;
}

void* myrealloc(void* ptr, size_t size) {
      size_t asize = ALIGN(size);
      if (ptr == NULL) { return NULL; }  
    
      block_mem_t* bmt_ptr = (block_mem_t*)ptr - 1;

     if (asize == get_size(bmt_ptr)) { return NULL; }
        
     // decrease   
     if (asize < get_size(bmt_ptr)) {
          if (!is_mapped(bmt_ptr)) {
                // bmt_ptr->size = get_size(bmt_ptr) | asize + sizeof(block_mem_t);       25016, bit to 0
                size_t left_size = get_size((block_mem_t*)ptr - 1) - (asize + sizeof(block_mem_t));
                bmt_ptr->size = asize + sizeof(block_mem_t) | (bmt_ptr->size & ~SIZE_MASK); // 25017, saves bit     
                fprintf(stderr, "bitting in realloc\n");
                void* bitted_part = (uint8_t*)bmt_ptr + asize + sizeof(block_mem_t); 
                ((block_mem_t*)bitted_part)->size = left_size;
                ((block_mem_t*)bitted_part)->next_size = asize + sizeof(block_mem_t);
                fprintf(stderr, "BITTED_PART->SIZE CHECK: %zu, LEFT_SIZE: %zu\n", get_size((block_mem_t*)bitted_part), left_size);
                make_next_allocated((block_mem_t*)bitted_part - 1); 
                make_allocated((block_mem_t*)bitted_part - 1);
                make_unmapped((block_mem_t*)bitted_part - 1);
                myfree(bitted_part);
                ((block_mem_t*)ptr - 1)->size = (asize + sizeof(block_mem_t)) | (((block_mem_t*)ptr - 1)->size & ~SIZE_MASK); 
                
          } else { 
            mremap(ptr, get_size(bmt_ptr), asize + sizeof(block_mem_t), 0);
            bmt_ptr->size = asize + sizeof(block_mem_t) | (bmt_ptr->size & ~SIZE_MASK);     
          } 
          return ptr;
     }


    // increase    
      if (asize > get_size(bmt_ptr)) {
        if (asize >= 128 * 1024) {
           if (!is_mapped(bmt_ptr)){ 
                void* addr = mmap_call_func(asize);
                memcpy(addr, ptr, 0);
                return addr;
           } else {
                mremap(ptr, get_size(bmt_ptr), asize + sizeof(block_mem_t), 0);
                bmt_ptr->size = asize + sizeof(block_mem_t) | (bmt_ptr->size & ~SIZE_MASK);
                return ptr;
           }
        } else {        // if asize < 
               if (!is_mapped(bmt_ptr)) {
                    block_mem_t* next_addr = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr));
                    //uint8_t* na_comp_temp = (uint8_t*)next_addr;
                    uint8_t* program_break_p = (uint8_t*)sbrk(0);
                    if (next_addr != program_break_p) {
                        if (is_allocated(next_addr)) {          // if asize >= 128 * 1024 фри блок искать не нужно
                            block_mem_t* free_block = free_block_finder(asize);      
                            if (free_block == NULL) {                                   // what if only one block in heap , but size < asize
                                void* new_ptr = myalloc(asize);             // heap logic 
                                memcpy(new_ptr, ptr, asize);                              
                                myfree(ptr);                                      
                                return new_ptr;
                            } else {
                                free_block->size = asize + sizeof(block_mem_t) | (free_block->size & ~SIZE_MASK);
                                return (void*)(free_block + 1);
                            }
                         } else { // !is_allocated
                            // + UPDATE FREE_LIST, LAST BLOCK BITTING
                
                            size_t total = get_size(next_addr) + get_size(bmt_ptr);
                           
                            np = get_links(next_addr); // total > or =
                            fprintf(stderr, "TOTAL SIZE CHECHK: %zu, asize + sizeof(block_mem_t): %zu", total,  asize + sizeof(block_mem_t));

                            if (total > asize + sizeof(block_mem_t) || total == asize + sizeof(block_mem_t)) { // unition try
                                if (next_addr == free_list_head) {
                                    if (np->next != NULL) {
                                        np2 = get_links(np->next);
                                        np2->prev = NULL;
                                        free_list_head = np->next;
                                    } 
                                } else {
                                    if (np->next != NULL) {
                                        np2 = get_links(np->next);
                                        np2->prev = np->prev;
                                        free_links_t* np3 = get_links(np->prev);
                                        np3->next = np->next;
                                    }
                                }

                                size_t diff = 0; 

                                if (total > asize + sizeof(block_mem_t)) { 
                                    block_mem_t* bitted_part = (block_mem_t*)((uint8_t*)bmt_ptr + get_size(bmt_ptr));
                                    make_allocated(bitted_part);
                                    make_next_allocated(bitted_part);
                                    myfree(bitted_part + 1);   
                                    diff = (uint8_t*)bitted_part - (uint8_t*)next_addr; //  repeat autoconvert rules
                                } else {
                                    diff = total;
                                }
                                        
                                        
                                bmt_ptr->size = asize + sizeof(block_mem_t) + diff | (bmt_ptr->size & ~SIZE_MASK);  // check if correct
                                return (void*)(bmt_ptr + 1);
                            } else {
                                   // malloc + memcpy                    // depends on asize value? sbrk or mmap?
                                void* addr = myalloc(asize);            //  вроде норм все с аргментом          
                                fprintf(stderr, "BEFORE MEMCPY ALLOCATED CHECK: %d\n", is_allocated((block_mem_t*)addr - 1));
                                memcpy(addr, ptr, 0);
                                fprintf(stderr, "AFTER MEMCPY ALLOCATED CHECK: %d\n", is_allocated((block_mem_t*)addr - 1));
                                myfree(ptr); 
                                return addr;
                            }
                        } 
               }  else { // !is_mapped and next_addr == program_break_p     
                        size_t sbrk_size = (asize + sizeof(block_mem_t)) - get_size(bmt_ptr);   
                        void* sbptr = sbrk(sbrk_size); 

                        if (sbptr == (void*)-1) {
                             perror("realloc sbrk");
                             return NULL;
                        }
                        
                        block_mem_t* bmt_ptr = (block_mem_t*)ptr - 1;
                        bmt_ptr->size += sbrk_size;
                        return ptr;
                  }  
            }  else { // mapped, BACK TO sbrk + memcpy, MALLOC BETTER
                        block_mem_t* new_ptr = myalloc(asize);
                        memcpy(new_ptr, ptr, 0);
                        return (void*)(new_ptr - 1);
            }
        } 
     }  
  

    fprintf(stderr, "TESTTTTT\n");
    return NULL; 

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
		printf("RAZMER test1: %zu\n", get_size(memtest));
	}
    

	char* test2 = myalloc(size2);  
	if (test2 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test2 - 1;
      //  get_address(memtest);
		printf("RAZMER test2: %zu\n", get_size(memtest));
	}
    
	myfree(test1);   
	myfree(test2); 
    
	printf("THIRD STEP IS OK\n"); // case 2, merging, one free block atp 
	
	size_t size3 = 14;	 
	size_t size4 = 24;	
	size_t size5 = 32;

    fprintf(stderr, "---test3--\n");
	char* test3 = myalloc(size3);  
    get_address(heap_block);
    test3 = myrealloc(test3, 904);  // становится non-allocated pochemu to, double malloc to the same pointer make it ALLOCATED-NON ALLOCATED?  
	if (test3 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test3 - 1; // reuse - true
		fprintf(stderr, "RAZMER test3: %zu\n", get_size(memtest)); 
        get_address(memtest);
	}       // bitting, one block in FHD, 0x20+... free block was reused, new sbrk call, united with heap 32 bytes block  	

    fprintf(stderr, "-------TEST4------\n");
	char* test4 = myalloc(size4);  //   
	if (test4 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test4 - 1;
		printf("RAZMER test4: %zu\n", get_size(memtest));
    } //     

	char* test5 = myalloc(size5); 
	if (test5 != NULL) {
		block_mem_t* memtest = (block_mem_t*)test5 - 1;
        get_void_address(memtest); 
		printf("RAZMER test5: %zu\n", get_size(memtest));
	}       // 

	//myfree(test5);

    // 

    test5 = myrealloc(test5, 338); 
    
	myfree(test4); // CASE 2: TOO BIG FOR PROGRAM BREAK P 
    
    fprintf(stderr, "TEST3 ALLOCATED CHECK BEFORE MYFREE:%d", is_allocated((block_mem_t*)test3 - 1));
	myfree(test3); // allocated  with malloc        

	fprintf(stderr, "4th step is ok!!\n"); // 

    size_t size6 = 231231; 
    size_t size7 = 15;
    size_t size8 = 2323;
    size_t size9 = 101;
    size_t size10 = 33333;
    size_t size11 = 215;
    size_t size12 = 44404;

    char* test6 = myalloc(size6);
    char* test7 = myalloc(size7); 
    char* test8 = myalloc(size8);
    fprintf(stderr, "TEST TIME-----------\n");
    char* test9 = myalloc(size9);
    char* test10 = myalloc(size10);
    char* test11 = myalloc(size11);
    char* test12 = myalloc(size12);
    get_void_address(test12);
    fprintf(stderr, "-----\n");
   // myfree(test10);
    fprintf(stderr, "FREEEEEEEEEEEEEEEEEEE TEST7 STARTED!------------\n");
    myfree(test7); 
    fprintf(stderr, "FREEEEEEEEEEEEEEEEEEE TEST7 OVER!------------\n");
    myfree(test12);         // free_list - 3 blocks, 33333/32/44404

   

    get_void_address(free_list_head); //  OK, test12 - head 
    get_void_address(   (get_links(free_list_head)->next) );

    get_void_address(   (get_links(get_links(free_list_head)->next)->next) );
   // get_void_address(   (get_links(get_links(get_links(free_list_head)->next)->next)->next) ); 

    fprintf(stderr, "FREE LIST TEST OVER\n");
    // OK

    char* test13 = myalloc(32133); // free_block should find 44404 block, bitting

    fprintf(stderr, "---------------------------\n");
    char* test9_tmp = myrealloc(test9, 56666);         
     if (test9_tmp != NULL) {
            test9 = test9_tmp;
    } 

    fprintf(stderr, "TEST9 ADDRESS: ");
    get_address((block_mem_t*)test9); 
    fprintf(stderr, "TEST9 MAPPED?:%d\n", is_mapped((block_mem_t*)test9 - 1));




/*    fprintf(stderr, "------\n");
    get_void_address(test8);                            
    get_address( (block_mem_t*)test9 - 1       );       // test 9, test 8 10M bytes diff    
    get_void_address(test9);
    fprintf(stderr, "+ %zu\n",       get_size(    (block_mem_t*)test10 - 1           ));
    fprintf(stderr, "ALLOCATED TEST10?: %d\n",    is_allocated(    (block_mem_t*)test10 - 1           )); */

    myfree(test9);        // sbrk calls  

    
    fprintf(stderr, "------FINAL REALLOCS TEST-----\n");
    test6 = myrealloc(test6, 330340);// just remmap ok
    fprintf(stderr, "------TEST8------------------- WITH  SIZE %zu\n", get_size((block_mem_t*)test8 - 1));
    test8 = myrealloc(test8, 32);   // not ok, OLD SIZE :  2344, new block should be 48, left part should be 2296, OK
    test9 = myrealloc(test9, 11111); // 

    //fprintf(stderr, "TEST9 ALLOCATED PERED MYFREE TEST8? %d\n", is_allocated((block_mem_t*)test9 - 1));
    

    myfree(test8);    // перед 8 свободынй блок имеется и после тоже, это case 3, не 1, это во первых, зайдя в 1 рассчитывает мусорный сайз прев блока. 
                      // то есть в структуе биттед блока не хватает сайз данных, хотя откуда 6565655 число ебанутое если есть 
                      // начнем с того почему тест 7 для него занятый, имеет ли структура тест8 корректные данные о размере некст блока
                      // откуда вообще должен браться next_size, только при освобождении?
    myfree(test6);




    fprintf(stderr, "5th step is ok!!\n");

  /*  size_t a = 180000;
    size_t c = 190290; 

    char* test6 = myalloc(a);
    myfree(test6);
    fprintf(stderr, "OK\n");
    test7 = myalloc(c);
    myfree(test7);  */  

    

}










          /*    size_t mem_page_size = (size_t)(raw_page_size);
                size_t map_len = ((asize + (mem_page_size - 1)) / mem_page_size) * mem_page_size; // для округления, 1 or 4096 = one page, 4097 - two pages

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
                make_mapped(addr); 
                return (void*)(addr + 1); 
            }
          } */
