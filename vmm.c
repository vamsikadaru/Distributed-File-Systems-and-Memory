#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ─── Constants ──────────────────────────────────────────────────────── */
#define PAGE_BITS        8          /* bits used for page number            */
#define OFFSET_BITS      8          /* bits used for offset within a page   */
#define PAGE_SIZE        (1 << OFFSET_BITS)   /* 256 bytes                  */
#define NUM_PAGES        (1 << PAGE_BITS)     /* 256 possible pages         */
#define TLB_CAPACITY     16         /* TLB holds at most 16 entries         */
#define MAX_FRAMES       256        /* upper bound on physical frame count  */
#define INVALID          -1         /* sentinel for "not present"           */
#define BACKING_STORE    "BACKING_STORE.bin"

/* ─── TLB — Translation Lookaside Buffer (LRU replacement) ───────────── */
typedef struct {
    int  page;      /* logical page number stored in this slot  */
    int  frame;     /* corresponding physical frame number      */
    int  lru_tick;  /* logical timestamp for LRU ordering       */
    int  valid;     /* 1 = entry is live, 0 = slot is empty     */
} TLBEntry;

static TLBEntry tlb[TLB_CAPACITY];
static int      tlb_clock = 0;  /* increments on every TLB access/add  */

/* Look up page in TLB; returns frame on hit, INVALID on miss.
   Updates the LRU timestamp on a hit so the entry ages correctly. */
static int tlb_lookup(int page)
{
    for (int i = 0; i < TLB_CAPACITY; i++) {
        if (tlb[i].valid && tlb[i].page == page) {
            tlb[i].lru_tick = tlb_clock++;   /* mark as most-recently used */
            return tlb[i].frame;
        }
    }
    return INVALID;
}

/* Insert or update a page->frame mapping in the TLB.
   Evicts the least-recently-used entry when all slots are occupied. */
static void tlb_insert(int page, int frame)
{
    /* Prefer an empty slot if one exists */
    int target = INVALID;
    for (int i = 0; i < TLB_CAPACITY; i++) {
        if (!tlb[i].valid) { target = i; break; }
    }

    /* No empty slot — find the LRU entry */
    if (target == INVALID) {
        int oldest_tick = tlb[0].lru_tick;
        target = 0;
        for (int i = 1; i < TLB_CAPACITY; i++) {
            if (tlb[i].lru_tick < oldest_tick) {
                oldest_tick = tlb[i].lru_tick;
                target = i;
            }
        }
    }

    tlb[target].page     = page;
    tlb[target].frame    = frame;
    tlb[target].lru_tick = tlb_clock++;
    tlb[target].valid    = 1;
}

/* Invalidate any TLB entry that maps to the given page (called on eviction) */
static void tlb_invalidate(int page)
{
    for (int i = 0; i < TLB_CAPACITY; i++) {
        if (tlb[i].valid && tlb[i].page == page)
            tlb[i].valid = 0;
    }
}

/* ─── Page Table & Physical Memory ───────────────────────────────────── */
static int   page_table[NUM_PAGES];          /* page -> frame, or INVALID   */
static int   frame_owner[MAX_FRAMES];        /* frame -> page (reverse map) */
static char  phys_mem[MAX_FRAMES * PAGE_SIZE]; /* flat physical memory array */

static int   num_frames   = MAX_FRAMES; /* configurable at runtime           */
static int   frames_used  = 0;          /* number of frames currently loaded */
static int   fifo_hand    = 0;          /* FIFO eviction pointer             */

/* Load a 256-byte page from the backing store into a chosen frame.
   Returns the frame number that was allocated.
   When all frames are occupied the FIFO hand selects the victim frame. */
static int load_page(int page, FILE *store)
{
    int frame;

    if (frames_used < num_frames) {
        /* Free frame available — just use the next one */
        frame = frames_used++;
    } else {
        /* All frames occupied — evict via FIFO */
        frame = fifo_hand;
        fifo_hand = (fifo_hand + 1) % num_frames;

        int victim_page = frame_owner[frame];
        page_table[victim_page] = INVALID;
        tlb_invalidate(victim_page);
    }

    /* Fetch the 256-byte page from backing store */
    fseek(store, (long)page * PAGE_SIZE, SEEK_SET);
    size_t n = fread(phys_mem + (size_t)frame * PAGE_SIZE, 1, PAGE_SIZE, store);
    if (n != PAGE_SIZE) {
        /* Pad with zeros if backing store is short (shouldn't happen normally) */
        memset(phys_mem + (size_t)frame * PAGE_SIZE + n, 0, PAGE_SIZE - n);
    }

    page_table[page]  = frame;
    frame_owner[frame] = page;
    return frame;
}

/* ─── Statistics ─────────────────────────────────────────────────────── */
static long total_refs   = 0;
static long tlb_hits     = 0;
static long page_faults  = 0;

/* ─── Main ───────────────────────────────────────────────────────────── */
int main(int argc, char *argv[])
{
    /* Parse command-line arguments */
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <addresses.txt> [num_frames]\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (argc >= 3) {
        int requested = atoi(argv[2]);
        if (requested > 0 && requested <= MAX_FRAMES)
            num_frames = requested;
        else {
            fprintf(stderr, "Error: num_frames must be between 1 and %d\n", MAX_FRAMES);
            return EXIT_FAILURE;
        }
    }

    /* Open address file */
    FILE *addr_fp = fopen(argv[1], "r");
    if (!addr_fp) {
        fprintf(stderr, "Error: cannot open '%s'\n", argv[1]);
        return EXIT_FAILURE;
    }

    /* Open backing store */
    FILE *store_fp = fopen(BACKING_STORE, "rb");
    if (!store_fp) {
        fprintf(stderr, "Error: cannot open '%s'\n", BACKING_STORE);
        fclose(addr_fp);
        return EXIT_FAILURE;
    }

    /* Initialise data structures */
    memset(page_table,  INVALID,  sizeof(page_table));   /* -1 everywhere   */
    memset(frame_owner, INVALID,  sizeof(frame_owner));
    memset(tlb,         0,        sizeof(tlb));           /* all slots empty */

    /* Process each logical address */
    unsigned int raw_addr;
    while (fscanf(addr_fp, "%u", &raw_addr) == 1) {
        /* Mask to 16 bits */
        unsigned int logical = raw_addr & 0xFFFF;
        int page   = (logical >> PAGE_BITS) & 0xFF;  /* upper 8 bits */
        int offset =  logical               & 0xFF;  /* lower 8 bits */

        total_refs++;

        /* Step 1 — TLB lookup */
        int frame = tlb_lookup(page);
        if (frame != INVALID) {
            tlb_hits++;
        } else {
            /* Step 2 — Page table lookup */
            frame = page_table[page];
            if (frame == INVALID) {
                /* Step 3 — Page fault: load from backing store */
                page_faults++;
                frame = load_page(page, store_fp);
            }
            /* Bring into TLB for future hits */
            tlb_insert(page, frame);
        }

        /* Compute physical address and read signed byte */
        int physical = (frame << OFFSET_BITS) | offset;
        int8_t value = (int8_t) phys_mem[(size_t)frame * PAGE_SIZE + offset];

        printf("0x%04x -> 0x%04x: %d\n", logical, physical, (int)value);
    }

    fclose(addr_fp);
    fclose(store_fp);

    /* Print statistics */
    if (total_refs > 0) {
        printf("Page-fault rate: %.2f%%\n", 100.0 * page_faults / total_refs);
        printf("TLB hit rate: %.2f%%\n",    100.0 * tlb_hits    / total_refs);
    }

    return EXIT_SUCCESS;
}
