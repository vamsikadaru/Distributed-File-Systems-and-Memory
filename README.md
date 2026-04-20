# Virtual Memory Manager (VMM)

A C implementation of a Virtual Memory Manager that translates 16-bit logical addresses to physical addresses using a TLB, a page table, and demand paging from a backing store.

---

## Project Specifications

| Parameter | Value |
|---|---|
| Virtual address space | 2¹⁶ = 65,536 bytes |
| Page / frame size | 256 bytes (2⁸) |
| Page number bits | 8 (upper byte of logical address) |
| Page offset bits | 8 (lower byte of logical address) |
| TLB capacity | 16 entries (LRU replacement) |
| Page table entries | 256 |
| Phase 1 — Physical frames | 256 (no eviction needed) |
| Phase 2 — Physical frames | 128 (FIFO frame replacement) |

---

## Files

| File | Description |
|---|---|
| `vmm.c` | Main VMM source — TLB, page table, demand paging, FIFO replacement |
| `BACKING_STORE.bin` | Binary backing store (65,536 bytes, 256 pages × 256 bytes each) |
| `addresses.txt` | 1,000 logical addresses to translate |
| `correct.txt` | Reference output for verification |
| `output.txt` | Phase 1 output (256 frames) |
| `output_128_frames.txt` | Phase 2 output (128 frames, FIFO replacement) |
| `README.md` | This file |

---

## How to Compile and Run

### Step 1 — Compile
```bash
gcc -Wall -Wextra -o vmm vmm.c
```

### Step 2 — Run Phase 1 (256 frames)
```bash
./vmm addresses.txt
```

### Step 3 — Run Phase 2 (128 frames, triggers FIFO eviction)
```bash
./vmm addresses.txt 128
```

### Step 4 — Verify against reference
```bash
diff output.txt correct.txt
```

---

## Design Overview

### Address Translation Steps

1. **Mask** the raw integer to 16 bits: `logical = raw & 0xFFFF`
2. **Split**: page number = upper 8 bits, offset = lower 8 bits
3. **TLB lookup** (LRU): if hit → get frame, increment TLB hit counter
4. **Page table lookup**: if hit → get frame, insert into TLB
5. **Page fault**: load 256-byte page from `BACKING_STORE.bin` into a frame, update page table and TLB
6. **Output**: `physical = (frame << 8) | offset`, read `int8_t` at that location

### TLB Replacement — LRU
Each TLB entry carries an `lru_tick` timestamp. On every access the hit entry's tick is refreshed. On eviction the entry with the smallest tick is replaced.

### Frame Replacement — FIFO (Phase 2)
A circular `fifo_hand` pointer advances through frames. When memory is full the hand's current frame is evicted: its page table and TLB entries are invalidated and the incoming page is loaded into that frame.

---

## Results

### Phase 1 — 256 frames
| Metric | Value |
|---|---|
| Total addresses | 1,000 |
| Page faults | 249 |
| Page-fault rate | **24.90%** |
| TLB hits | 46 |
| TLB hit rate | **4.60%** |

### Phase 2 — 128 frames (FIFO replacement)
| Metric | Value |
|---|---|
| Total addresses | 1,000 |
| Page faults | 536 |
| Page-fault rate | **53.60%** |
| TLB hit rate | **4.40%** |

### Why these numbers?
- Addresses are **randomly distributed** across the 65,536-byte space — there is no temporal or spatial locality.
- With 16 TLB entries covering 256 possible pages, the theoretical TLB hit ceiling for random access is 16/256 = 6.25%. The observed ~4.6% is consistent with this.
- In Phase 2, halving physical memory to 128 frames means each new page access is more likely to evict a page that will be needed again, roughly doubling the fault rate.
