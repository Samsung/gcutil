# bdwgc rebase progress (branch: bdwgc_8_3_pre_260715)

## Goal
Rebase our Escargot-custom bdwgc fork onto upstream bdwgc's flat repo layout
(no `bdwgc/` subfolder — files live at repo root, matching upstream since
upstream commit `255d08f6` "Move bdwgc files back to repository root
folder"). Historically our commits were made when the repo had a `bdwgc/`
subfolder (see `9ba5fe9e` "Move files based on our structure"), so their
diffs reference `bdwgc/xxx.c` paths that no longer exist.

Base: `14d2f690` "Update cmake file" (already has the Escargot-custom
CMakeLists.txt, but not yet the GCUtil wrapper sources).

Sibling reference branch: `bdwgc_8_3_pre_main`.

---

## How to use this document (next rebase)

Each feature (F1–F36) is a self-contained **implementation spec**: it describes
what the end state should look like, not a mechanical diff to apply. Upstream
code will have drifted, so line numbers and surrounding context will differ —
read the spec, find the equivalent location in the new upstream by content,
and apply the change.

For reference, each feature also lists:
- `git diff` command: run on THIS branch to see the actual net change
- Commit history: individual commits on THIS branch for fallback

Apply features in dependency order (see graph below). If a feature's spec is
ambiguous, run the `git diff` command and/or inspect the individual commits.

### Rebase order (dependency-sorted)

```
Step  Feature  Description                          Depends on
────  ───────  ───────────────────────────────────  ──────────────
 1    F1       Foundation: bdwgc 7.5-era updates    (base)
 2    F2       Sync to bdwgc release-8.0             F1
 3    F3       Platform macro rename                 F1
 4    F4       32-bit address mode                   F1
 5    F5       Finalizer changes                     (independent)
 6    F6       Debug/release build toggles           (independent)
 7    F7       Data-start detection                  F3
 8    F8       GC_realloc_no_shrink                  (independent)
 9    F9       GCUtil wrapper                        (independent)
10    F10      Thread isolation (GC_THREAD_ISOLATE)  F1, F2
11    F11      TLS access                            F10
12    F12      UFFDWP VDB + monitor thread lifecycle F10
13    F13      Cross-isolate VDB                     F10, F12
14    F14      EAGER_SWEEP conditional enablement    F1
15    F15      Misc new features                     F9 (for F15b only)
16    F16      Raise MAXOBJKINDS under SMALL_CONFIG  (independent)
17    F17      GCUTIL_NOSYS_BAREMETAL CMake option   (independent)
18    F18      GC_push_marked honours GC_DS_PROC     F1
19    F19      Getter for the plausible heap bounds  F10
20    F20      Header cache optimization             (independent)
21    F21      Simplify custom mark procedures       F1
22    F22      Dynamic descriptor update API         (independent)
23    F23      Explicitly typed alloc debug support  F9
24    F24      Block-alloc GC trigger: net + scaled   F1
25    F25      Coalesce free blocks before GC        F1, F24
26    F26      Aligned 4-GiB compressed heap cage    F4, F10
27    F27      Massif tracking for GC allocations    F9
28    F28      Discard scans of freed large objects  (independent)
29    F29      Compressed64 8-byte granules          F4
30    F30      Finalized closure in allocation tail F15b
31    F31      Reuse small free-block size classes   F24, F25
32    F32      Shared four-byte bitmap descriptors   F1, F4, F20, F26
33    F33      Direct consecutive four-byte scans    F32
34    F34      Respect GC policy at trigger sites    F24
35    F35      Return excess mapped free pages       (independent)
36    F36      Final shutdown before library unload F10, F11, F12, F13
```

Dependency graph:
```
F1 ─┬─→ F2 ─→ F10 ─┬─→ F11
    │              ├─→ F12 ─→ F13
    │              └─→ (F14 can go anytime after F1)
    ├─→ F3 ─→ F7
    ├─→ F4 (independent)
    ├─→ F5 (independent)
    ├─→ F6 (independent)
    ├─→ F8 (independent)
    └─→ F9 (independent, but needs CMakeLists from base)
F15: standalone (F15b needs F9 for GCUtil.h)
F16: standalone (independent)
F17: standalone (independent)
F18: needs F1 (custom mark procs); only observable together with F4
F19: needs F10 (the heap bounds are only thread-local under GC_THREAD_ISOLATE)
F20: standalone (independent)
F21: needs F1 (custom mark procs)
F22: standalone (independent)
F23: needs F9 (for GCUtil.h)
F24: needs F1 (it reshapes F1's periodic GC trigger)
F25: needs F1 and F24 (it searches free blocks before collecting)
F26: needs F4 and F10 (replaces low-address mmap with a per-isolate cage)
F27: needs F9 (wraps the GCUtil allocation macros)
F28: standalone (independent mark-stack fix)
F29: needs F4 (compressed-pointer build flag; changes the allocation ABI)
F30: needs F15b (same layout for normal and atomic finalized kinds)
F31: needs F24 and F25 (adjusts their free-list search before collection)
F32: needs F1, F4, F20 and F26 (typed kinds, header cache and the cage)
F33: needs F32 (extends its cached marking format and finalization handling)
F34: needs F24 (adds a guard to its pre-block collection decision)
F35: standalone (requires upstream USE_MUNMAP support)
F36: needs F10-F13 (retires collector, TLS keys, VDB threads and registries)
```

---

## F1. Foundation: bdwgc 7.5-era base updates

**Depends on:** nothing (foundation)
**Provides for others:** `ok_eager_sweep` field, `GC_n_set_marks` (always-compiled),
custom mark procs, `GC_dump_for_graph`, periodic GC trigger, data-start handling

### What to do

1. **`struct obj_kind` (gc_priv.h):** Add a new `GC_bool ok_eager_sweep;` field
   with comment "Sweep unmarked object immediately." Add `OK_EAGER_SWEEP_INITZ`
   macro as `, FALSE` (used in the static initializer of `GC_obj_kinds[]`).

2. **`GC_n_set_marks` (gc_priv.h + reclaim.c):** Move the declaration and
   definition of `GC_n_set_marks` (and its `count_ones` helper) OUT of the
   `#ifndef NO_DEBUGGING` guard so it is always compiled (both debug and
   release). `GC_count_set_marks_in_hblk` stays debug-only. Rationale:
   `GC_gather_information_for_escargot` calls it unconditionally.

3. **`GC_mark_and_push_custom` (mark.c):** Add custom mark proc. When pushing
   contents, cast `arr[i].from` to `ptr_t` (same as `arr[i].to` already does).

4. **`GC_dump_for_graph` (gc_priv.h):** Add declaration.

5. **`allochblk.c`:** Add periodic GC trigger inside the block allocation path.
   Apply it in the form F24 leaves it in, not the original fixed-threshold one.

6. **`reclaim.c`:** Add `GC_print_block_list()`, `GC_count_set_marks_in_hblk()`,
   and `GC_gather_information_for_escargot()` functions. Do NOT add
   `#define EAGER_SWEEP` at the top of the file — that was a temporary measure
   later replaced by F14's conditional logic.

7. **`GC_init` (misc.c):** Add reset logic for GC state at init.

8. **Data-start handling (os_dep.c):** Add TIZEN/ANDROID data-start detection
   (will be renamed to HOST_TIZEN/HOST_ANDROID in F3).

9. **finalize.c:** Add retry note comment.

10. **Backtrace detail:** Expand backtrace output.

**Skip:** `GC_debug_header_size=0` (upstream made it `const`),
`GC_n_set_marks` reimplementation (upstream already has it).

**Reference:** `git diff 14d2f690..3e266913`
**Commits:** `3e266913` ← `dd51ff197` (squashed: ptr_t cast fix + NO_DEBUGGING guard fix)

---

## F2. Sync to bdwgc release-8.0

**Depends on:** F1

### What to do

1. **`GC_register_mark_stack_func` (gc_mark.h + mark.c):** Add the API function
   that registers a custom mark stack function.

2. **gc_cpp.h:** Simplify the OOM check in `operator new`.

3. **`GC_throw_bad_alloc`:** Do NOT add — gc_badalc.cc is not in the CMake glob,
   so it would cause a link failure.

**Reference:** `git diff 3e266913..e607b16e`
**Commits:** `e607b16e` ← `f1aaad541`

---

## F3. Platform macro rename

**Depends on:** F1
**Provides for:** F7

### What to do

Rename all occurrences of `TIZEN` → `HOST_TIZEN` and `PLATFORM_ANDROID` →
`HOST_ANDROID` across all files (gcconfig.h, os_dep.c, etc.). This matches
upstream's naming convention.

**Reference:** `git diff e607b16e..84c4cd55`
**Commits:** `84c4cd55` ← `5ee41a187`

---

## F4. 32-bit address mode (ESCARGOT_USE_32BIT_IN_64BIT)

**Depends on:** F1

**Current end state:** F26 replaces the low-4-GiB POSIX allocation path below
with an aligned 4-GiB cage. Keep these steps only to understand the historical
implementation and the Windows fallback, which F26 does not change.

### What to do

1. **`ESCARGOT_USE_32BIT_IN_64BIT` macro (gcconfig.h or gc_priv.h):** Define the
   build flag. When enabled, the GC restricts all allocations to the low 4GB of
   address space. Provide an `#else` fallback with the original plain `mmap` call
   so the code compiles without the flag.

2. **Custom iterable mark proc (mark.c):** Change the signature of the custom
   iterable mark proc to match the 32-bit-in-64bit requirement.

3. **`GC_unix_mmap_get_mem` (os_dep.c):** Add a `MAP_FIXED` loop that searches for
   memory below the 4GB boundary. Use `word` type for address arithmetic (not
   `ptr_t`), and `MAKE_CPTR()` / `ADDR()` for conversions.

4. **mach_dep.c:** Expand 32-bit `jmp_buf` register slots to 64-bit width so the
   register dump captures full 64-bit register values.

5. **os_dep.c mmap retry:** If an `mmap` result crosses the 4GB boundary, retry
   the search starting from 0x1000. Use `MAP_FIXED_NOREPLACE` and a 4GB range.

6. **Windows VirtualAlloc retry (os_dep.c):** On Windows with ClangCL, force
   32-bit address mode by retrying `VirtualAlloc` if the result is above 4GB.
   Adapt to the current (possibly more complex) `VirtualAlloc` call structure.
   **Note:** This path is untested (no Windows toolchain).

**Reference:** `git diff 84c4cd55..9ed82654`
**Commits:** `d764e911` ← `1aea7956f`, `6abeca1e` ← `fadda31f9`,
`b986d735` ← `64a2ee3ad`, `9ed82654` ← `da71abca1`

---

## F5. Finalizer changes

**Depends on:** nothing

### What to do

1. **Disable nested finalizer (finalize.c + pthread_support.c):** Prevent a
   finalizer from triggering another finalizer invocation. Add a guard that
   blocks re-entrant finalizer calls.

2. **Move nest-check into `GC_invoke_finalizers()` (finalize.c):** Move the
   `GC_check_finalizer_nested()` call from the internal helper into the public
   `GC_invoke_finalizers()` API function itself. Wrap the call in `LOCK()`/`UNLOCK()`
   because the THREADS variant of `GC_check_finalizer_nested()` asserts
   `I_HOLD_LOCK()` and the call site previously held no lock.

**Reference:** `git diff 84c4cd55..12daccba -- finalize.c pthread_support.c include/private/gc_priv.h`
**Commits:** `eef01120` ← `897d923e1`, `12daccba` ← `7741a006b`

---

## F6. Debug/release build toggles

**Depends on:** nothing

### What to do

These are mostly independent `#ifdef` / CMake changes. Apply all that are not
already upstream:

1. **`GC_USR_PTR_FROM_BASE` (gc_priv.h):** Gate this macro under `GC_DEBUG` only.
   As a consequence, `start` becomes `const char*` and `proc()` takes `void*`
   (this is upstream `4565459f` — fold it in).

2. **Retry ABORTs (alloc.c):** Remove the `ABORT("Too many retries")` calls in
   `GC_alloc_large` and `GC_allocobj`.

3. **Windows operator-new (gc_cpp.h):** Under `_MSC_VER`, disable operator-new
   overriding.

4. **Interior pointer (CMakeLists.txt):** Add `-DNO_ALL_INTERIOR_POINTERS=1` to
   release build flags. Upstream already has the native `NO_ALL_INTERIOR_POINTERS`
   macro — use it instead of hand-written `#ifdef NO_DEBUGGING` hunks.

5. **`get_have_errors` (gc_priv.h or relevant file):** Under `NO_DEBUGGING`, make
   `get_have_errors()` return FALSE. Apply to the correct non-atomic branch (there
   may be a pre-existing coincidental name collision with a different
   `get_have_errors` gated by `NO_FIND_LEAK && SHORT_DBG_HDRS` — use the right one).

6. **Symbol export (CMakeLists.txt):** Ensure `-DGC_BUILD=1 -DGC_VISIBILITY_HIDDEN_SET=1`
   is present (may already be there from base).

**No-ops (skip entirely):**
- MAXOBJKINDS increase for debug mode — already upstream
- "Heap grown while GC disabled" warning — upstream has `NO_WARN_HEAP_GROW_WHEN_GC_DISABLED` toggle
- stdint.h include fix — already added proactively in F4

**Reference:** `git diff 12daccba..58a8fdf7`
**Commits:** `c99c71bf` ← `602940c03`, `c1d8b18b` ← `9284ebe90`,
`c546e625` ← `056ce8a80`, `c13ed17c` ← `7de13bc7`, `09e8184f` ← `4ea59cd2`,
`58a8fdf7` ← `501c115a`

---

## F7. Data-start detection

**Depends on:** F3 (uses `HOST_TIZEN`/`HOST_ANDROID` macros)

### What to do

In `GC_init_linux_data_start` (os_dep.c):
1. Check `GC_no_dls` BEFORE other data-start detection methods. If `GC_no_dls`
   is set, skip the `dl`-based detection entirely.
2. Remove the `HOST_TIZEN`/`HOST_ANDROID` early-return block that was previously
   short-circuiting data-start detection on those platforms.

**Reference:** `git diff 58a8fdf7..20ef9291 -- os_dep.c`
**Commits:** `20ef9291` ← `f8be9407`

---

## F8. GC_realloc_no_shrink

**Depends on:** nothing

### What to do

1. **mallocx.c:** Add `GC_realloc_no_shrink()` — like `GC_realloc` but never
   shrinks the block. Insert it between `GC_realloc` and `GC_reallocf`.
2. **gc.h:** Add `GC_REALLOC_NO_SHRINK` macro that maps to the function.

**Reference:** `git diff 20ef9291..61163f25`
**Commits:** `61163f25` ← `ec2cbd4f`

---

## F9. GCUtil wrapper

**Depends on:** CMakeLists.txt from base commit `14d2f690`

### What to do

1. **Create wrapper files:**
   - `include/Allocator.h` — Allocator class declaration
   - `Allocator.cpp` — Allocator class implementation (at repo root, not `include/`)
   - `include/GCUtil.h` — Public GCUtil API (includes gc headers, Allocator)
   - `include/GCUtilInternal.h` — Internal helpers
   - `include/LeakChecker.h` / `LeakChecker.cpp` — Leak checker

2. **GCUtil.h includes:** Use `<gc/...>` paths for `gc_mark.h`, `gc_typed.h`,
   `gc_allocator.h`, `gc_backptr.h` (no top-level backward-compat shims exist
   upstream, unlike `gc.h`/`gc_cpp.h`). Keep `#include <gc.h>` as-is.

3. **Allocator.cpp:** Add `#include <cstdio>` (needed for `std::malloc` etc.).

4. **CMakeLists.txt:** Add `NO_WARN_HEAP_GROW_WHEN_GC_DISABLED` to the internal
   cflags. Ensure the wrapper .cpp files are in the build glob.

**Reference:** `git diff 61163f25..88a55e42`
**Commits:** `e7169bd1` ← `9108ca32` (partial), `88a55e42` ← `75448bcb`

---

## F10. Thread isolation (GC_THREAD_ISOLATE)

**Depends on:** F1, F2
**Provides for:** F11, F12, F13

### What to do

This is the largest feature. Goal: make every GC global variable thread-local
(`__thread`) so each thread runs an independent GC instance.

1. **New build flag (gcconfig.h):** Define `GC_THREAD_ISOLATE`. It is mutually
   exclusive with `GC_THREADS`. When set, all `GC_EXTERN` globals become
   `MAY_THREAD_LOCAL` (=`__thread`).

2. **`MAY_THREAD_LOCAL` / `GC_MAY_THREAD_LOCAL` macros (gcconfig.h,
   gc_config_macros.h):** Define them. Under `GC_THREAD_ISOLATE`, they expand to
   `__thread`. Otherwise, they expand to nothing (plain global).

3. **`struct _GC_arrays` (gc_priv.h):** This struct already exists upstream and
   holds many GC globals. Mark it `MAY_THREAD_LOCAL` so each thread gets its own
   copy. Add `GC_data_start` if not present.

4. **All .c files:** Change every `GC_EXTERN` global to `MAY_THREAD_LOCAL GC_EXTERN`.
   Many symbols (GC_root_size, GC_blocked_sp, GC_is_initialized, GC_debugging_started,
   GC_have_errors, GC_manual_vdb, GC_incremental, GC_fail_count, GC_bytes_found,
   GC_reclaimed_bytes_before_gc, etc.) are already inside `struct _GC_arrays`
   upstream — those are automatically covered.

5. **`GC_obj_kinds` static initializer (reclaim.c or wherever defined):** The
   static initializer cannot take the address of thread-local arrays. Zero it out
   and do runtime init in `GC_init()` instead.

6. **`GC_init()` runtime-init block (misc.c):** Add initialization for:
   - `GC_objfreelist_ptr` and all `*_ptr` vars that lost their const+static initializer
   - `GC_obj_kinds[].ok_freelist`
   - Any other vars that were previously statically initialized but now need
     runtime init because they're thread-local

7. **`GC_fl_builder_count`:** This was moved from reclaim.c to mark.c upstream.
   Ensure the extern declaration in gc_priv.h and the definition in mark.c are
   both present and thread-local.

8. **mallocx.c `*_ptr` vars:** These lose their `const` + static initializer when
   made thread-local. They need runtime init (added in step 6).

9. **Audit for missed globals:** After applying all the above, compile all .c
   files with `-DGC_THREAD_ISOLATE=1` and run `readelf -sW` on the output. Grep
   for non-TLS `OBJECT` symbols with `GC_` prefix. Any found must be made
   `MAY_THREAD_LOCAL`. Known gaps found in the original rebase:
   - `GC_quiet` (extern decl in gc_priv.h)
   - `GC_on_os_get_mem` (alloc.c)
   - `GC_has_static_roots` (dyn_load.c — not even in the original diff)
   - `mprotect_vdb_disallowed` (os_dep.c)

10. **`MAY_THREAD_LOCAL volatile`:** Ensure there is a space between
    `MAY_THREAD_LOCAL` and `volatile` (original had `MAY_THREAD_LOCALvolatile`).

11. **`GC_API` for exported thread-local globals:** Ensure public API globals
    (such as `GC_least_plausible_heap_addr` and `GC_greatest_plausible_heap_addr` in
    `alloc.c`) keep their `GC_API` specifier on their definitions when they are
    made `MAY_THREAD_LOCAL` to match their declarations in `include/gc/gc_mark.h`.
    `GC_API` alone is not enough for a client in *another* module, though:
    thread-local data cannot be imported across a DLL boundary on Windows, so
    these two also need the getter added in F19.

### Verification
- Compile all 30 .c files with `-DGC_THREAD_ISOLATE=1`
- `readelf -sW` audit: 0 non-TLS `GC_`-prefixed `OBJECT` symbols
- Plain (non-isolate) build also compiles clean

**Reference:** `git diff 88a55e42..fba57076`
**Commits:** `db50e0c4`–`fba57076` ← `ccadcd110` (6 parts)

---

## F11. TLS access

**Depends on:** F10 (thread isolation must be in place — TLS access is for
thread-local `GC_arrays`)

### What to do

This feature provides two alternative mechanisms to access thread-local
`GC_arrays` without using the compiler's `__thread` keyword directly (needed for
bare-metal / non-pthread environments).

#### Option A: `ENABLE_TLS_ACCESS_BY_ADDRESS`

1. **TLS base address (misc.c or new file):** Implement `GC_tls_base_address()`
   that reads the thread pointer directly via inline asm:
   - x86-64: `movq %fs:0, %rax` (or `%gs` depending on TLS model)
   - x86: `movl %fs:0, %eax`
   - Other arches: see Option B's asm additions

2. **Cached TLS offset (misc.c):** At `GC_init()` time, compute the byte offset
   of `GC_arrays_instance` within the TLS block by subtracting the TLS base from
   its address. Cache this offset. All subsequent accesses to `GC_arrays` fields
   go through `GC_tls_base_address() + cached_offset`.

3. **`GC_obj_kinds` access:** Same approach — cache the offset of
   `GC_obj_kinds_instance` (or use `GC_arrays_instance` if merged, see Option B).

#### Option B: `ENABLE_TLS_ACCESS_BY_PTHREAD_KEY`

1. **Locate pthread TCB key-slot (misc.c):** Write a magic value to the first
   available `pthread_key_t`, then find the word holding it at a constant
   offset from the thread pointer. Cache that offset. Use `getpagesize()` for
   the scan window size (not a hardcoded 4KB). On LP64, use a 64-bit magic
   constant. The details below are all load-bearing — the naive version of
   this step is subtly wrong on half the supported targets.

   - **Scan direction is a property of the libc, not of the architecture.**
     glibc places `struct pthread` at the thread pointer on TLS_TCB_AT_TP
     targets (x86, x86_64) but immediately *below* it on TLS_DTV_AT_TP
     targets (arm, aarch64, riscv), where the offset is therefore negative.
     bionic keeps `bionic_tls` *above* the thread pointer on every
     architecture. Since glibc/aarch64 and bionic/aarch64 disagree, the
     direction cannot be selected by `#if` on the target arch alone. Scan
     both directions, one page each — but start with the direction the
     libc/arch pair makes likely (`GC_TLS_KEY_SLOT_BELOW_TP`): a scan that
     fails walks its whole page, and neither libc guarantees that much
     mapped memory on the far side (glibc/TLS_TCB_AT_TP puts `struct
     pthread` at the very end of the thread's stack mapping, so the page
     above the thread pointer ends inside it). Walk the backward range from
     high to low: its low end is already past the start of the thread
     descriptor (the thread's own stack, or data below the initial break)
     and is where stale magics live.

   - **Verify every candidate with a second magic.** The value was just
     passed to `pthread_setspecific()`, so a copy may have been spilled onto
     the stack; only the real slot follows the key to a second value. When a
     candidate fails, restore the first magic and *keep scanning* — bailing
     out turns a stale copy encountered early into a false negative.

   - **On bionic, the offset can also be derived — use it as the fallback.**
     `bionic_tls` hangs off a thread-pointer slot of a known index
     (`TLS_SLOT_BIONIC_TLS`: −1 on arm/arm64, 9 on x86/x86_64, −9 on riscv)
     and `pthread_key_data_t key_data[]` is its first member, so the slot
     address follows from the key index, with no page limit on how far the
     index may reach — that is the one thing the scan cannot do, and the
     reason to keep this path. It runs only *after* the scan, though:
     scanning reads memory the thread is known to own, while this
     dereferences a word whose meaning rests on the slot index being right
     for this bionic. Both the index and the layout are implementation
     details, so reject the values that cannot be `bionic_tls` (null,
     misaligned, absurdly far from the thread pointer, key index past
     `PTHREAD_KEYS_MAX`) before dereferencing one, and verify the result
     with the magic like any other candidate.

   - **`GC_tls_gc_array_offset` must be signed** (`GC_signed_word`, not
     `word`): it is negative on glibc TLS_DTV_AT_TP targets.

   - **Do the key creation and the probe under `pthread_once()`.** `GC_init()`
     runs once per thread and reaches this point long before the allocator
     lock is usable, so the "is the offset already known" check cannot be a
     plain unsynchronised global read. Racing threads would each create a key
     of their own, probe the corresponding (different) offsets and all store
     the result; every loser would then reach its arrays through the winner's
     offset, i.e. through an unrelated key's slot.

   - **Re-verify the offset on every thread.** The probe runs on one thread
     only, so each later thread writes the magic through the (now
     process-wide) key and checks that it shows up at
     `GC_tls_base_address() + GC_tls_gc_array_offset` before storing
     `&GC_arrays_instance` there. Two `pthread_setspecific()` calls per
     thread, once. Without it, an offset that is right only on the probing
     thread silently turns every other thread's arrays access into a write
     through an unrelated key's slot; with it, that case aborts.
     `GC_arrays_pthread_key` is a plain global (not `MAY_THREAD_LOCAL`) so
     that the other threads have the key to check with.

   - **Known limitation (glibc only).** Once 32 or more keys
     (`PTHREAD_KEY_2NDLEVEL_SIZE`) are live at the moment GC creates its key,
     the slot moves into a per-thread `malloc`ed block that no fixed offset
     can address, and `GC_init()` aborts. Such a block can still land inside
     the searched range on the probing thread, in which case the probe
     *succeeds* and yields an offset that is wrong on every other thread —
     the per-thread re-verification above turns that into an abort as well,
     but it is still an abort. Creating the key from a library constructor,
     so the index stays low, would be the real remedy; not done (it would
     need a separate "created" flag, since glibc hands out key index 0 as a
     valid key).

2. **Store `&GC_arrays_instance` (misc.c):** Once per thread, store the address
   of this thread's `GC_arrays_instance` into the located key-slot. Future
   accesses read it back via the cached offset. A plain store is correct here;
   going through `pthread_setspecific()` only buys the `seq` field, which
   nothing reads because the key is private to the collector.

3. **Merge `GC_obj_kinds` into `struct _GC_arrays` (gc_priv.h):** Add a
   `GC_obj_kinds_instance[MAXOBJKINDS]` field to `struct _GC_arrays` so only one
   TLS offset is needed for both `GC_arrays` and `GC_obj_kinds`.

4. **`GC_tls_base_address()` asm (misc.c):** Add implementations for:
   - ARM32: appropriate thread-pointer read instruction
   - AArch64: `mrs x0, tpidr_el0`
   - RISCV: appropriate register read
   - I386: fix to `movl` (not `movq`)

#### Both options: `GC_init()` early-return fix

Under either TLS access mode, `GC_is_initialized` (which goes through TLS)
returns garbage at `GC_init()` entry because TLS is not yet set up. Fix: in
those modes, read `GC_arrays_instance._is_initialized` directly (bypassing the
TLS offset cache) for the early-return check.

### Verification
- 30-file compile in release+debug × {no flag, BY_ADDRESS, BY_PTHREAD_KEY}, all under GC_THREAD_ISOLATE
- `readelf -sW` confirms `GC_arrays_instance` is TLS and
  `GC_arrays_pthread_key` is a plain process-wide global.
- misc.c must also compile with the NDK cross compilers (`aarch64-linux-android*-clang`,
  `armv7a-linux-androideabi*-clang`), which is what exercises the `__BIONIC__` path.
  Confirm the path is really in the translation unit rather than silently
  preprocessed away: `<ndk-clang> -E ... misc.c | grep -c tls_key_slot_bionic`
  must be non-zero for Android and zero for the host compiler.
- F36's `tests/runtime_unload.py` covers repeated `dlopen` on one live host
  thread and verifies the key is retired before reload. Concurrent first-use
  probing still needs a test with N threads each running `GC_init()` and
  checking the offset on both TLS_TCB_AT_TP and TLS_DTV_AT_TP targets. The
  wrong-scan-direction bug on glibc/arm originally only surfaced on-device.

**Reference:** `git diff fba57076..425c8c86`
**Commits:** `65ee07f8` ← `4e50abb8`, `0daf8a4f` ← `434bc574`,
`155b19c3` ← `02ce390f`, `425c8c86` (new)

---

## F12. UFFDWP VDB + monitor thread lifecycle

**Depends on:** F10

### What to do

This feature enables userfaultfd-based write-protect VDB (more efficient than
mprotect-based VDB) and makes it work correctly under `GC_THREAD_ISOLATE`.

1. **Enable UFFDWP_VDB (CMakeLists.txt + gcconfig.h):**
   - CMakeLists.txt: For Linux + `GCUTIL_ENABLE_THREADING`, add
     `-DUFFDWP_VDB=1 -DNO_SOFT_VDB=1`.
   - gcconfig.h: Change `!defined(THREADS)` to
     `(!defined(THREADS) && !defined(GC_THREAD_ISOLATE))` in the
     `PREFER_MMAP_PROT_NONE` condition so the mmap PROT_NONE path is also
     active under GC_THREAD_ISOLATE.
   - **Note:** If also applying F13, use F13's CMakeLists.txt version instead
     (uffd-first + mprotect fallback, not uffd-only).

2. **Monitor thread TLS isolation (os_dep.c):**
   `uffdwp_monitor_thread()` runs as a separate OS thread. Under
   `GC_THREAD_ISOLATE`, `uffdwp_fd`, `GC_dirty_pages`, and `GC_page_size` are
   thread-local — the monitor thread would read its own uninitialized copies.
   Fix: create a `uffdwp_monitor_ctx` struct `{ int fd; int stop_fd; word *dirty_pages; size_t page_size; }`,
   heap-allocate it in the owning thread, and pass it through
   `create_background_thread()`'s `void *arg` parameter. The monitor thread
   copies the values out and frees the context immediately. F36 replaces the
   historical `create_detached_thread()` helper with this final form.
   - `create_background_thread()`: pass `void *arg` to `pthread_create()` and
     accept a `pthread_t *joinable_thread` output. A non-null output retains a
     joinable thread; a null output preserves the old detached behavior for
     callers such as the Darwin monitor.
   - `uffdwp_write_protect()`: add `int fd` parameter, use it instead of the global `uffdwp_fd`.
   - Replace `HBLK_PAGE_ALIGNED()` (which references `GC_page_size`) with
     `PTR_ALIGN_DOWN(addr, page_size)` using the captured page_size.

3. **Make `uffdwp_fd` thread-local (os_dep.c):**
   `static int uffdwp_fd` → `static MAY_THREAD_LOCAL int uffdwp_fd`.
   Safe because step 2 removed the monitor thread's direct reference.

4. **Monitor thread shutdown (os_dep.c + gc_priv.h + misc.c):**
   `GC_deinit()` must stop the monitor thread. Add `GC_dirty_deinit()` called
   from `GC_deinit()`.
   - Give the monitor thread a stop pipe: `uffdwp_stop_wfd` (MAY_THREAD_LOCAL)
     stores the write end.
   - Monitor thread: switch from blocking `read()` to `poll()` on both the uffd
     fd and the stop pipe read end. If the stop pipe fires (`POLLHUP`), break
     the loop, close both fds, and exit.
   - `GC_dirty_deinit()`: delegates to `uffdwp_dirty_deinit()`, which closes
     the pipe write end to wake `poll()` with `POLLHUP`, then joins the retained
     `uffdwp_monitor_tid` before returning (F36). Merely requesting shutdown
     cannot guarantee that a subsequent `dlclose()` will not unmap live code.
   - Only the monitor thread ever closes the real uffd fd (no close race).

5. **`GC_page_size` plain global (gc_priv.h + os_dep.c):**
   `MAY_THREAD_LOCAL size_t GC_page_size` → `size_t GC_page_size` (and
   `GC_real_page_size` likewise). It is set once from the OS page size and never
   changes per thread. The write-fault handler runs on arbitrary threads that
   may never have called `GC_init()`, so it must not be thread-local.

**Reference:** `git diff 425c8c86..6fffddfb`
**Commits:** `76c6f101`, `4fccf497`, `9375a0a1`, `ebcc9502`, `6fffddfb` (all new)

---

## F13. Cross-isolate VDB

**Depends on:** F10, F12

### What to do

Under `GC_THREAD_ISOLATE`, all GC data structures (dirty bitmap, heap section
list, header table) are thread-local. A plain thread writing into an object
received from another isolate faults, and the write-fault handler cannot
distinguish this from a real segfault — its TLS lookup reports "not found" and
it aborts. The TLS lookup itself can also segfault on threads that never ran
`GC_init()`.

1. **New files: `vdb_isolate.c` / `vdb_isolate.h`:**
   Process-global (non-TLS) registry of heap sections, using `malloc()`/`realloc()`
   dynamic arrays (no fixed cap). Two registries:
   - `range_registry`: records heap section address ranges that are mprotected
     (i.e., the owning thread has incremental GC on).
     - **Optimization:** Optimized `coalesce_ranges_locked` to $O(N \log N)$ using `qsort` and a single-pass compaction. Also optimized `GC_isolate_vdb_classify_fault` to use binary search ($O(\log N)$) instead of a linear search ($O(N)$) for looking up faulting addresses in `range_registry`.
   - `pending_queue`: pages where a cross-isolate write was detected, waiting for
     the owning isolate to claim them.

2. **Register heap sections (os_dep.c or alloc.c):** When a heap section is
   added to the heap AND the registering thread's `GC_incremental` is on, record
   it in `range_registry` via `mark_range_locked()`.

3. **Write-fault handler (os_dep.c):**
   - First, guard the TLS lookup on `GC_is_initialized` (read directly via
     `GC_arrays_instance` under TLS-by-address/pthread-key modes) to avoid
     segfault-inside-lookup on threads that never ran `GC_init()`.
   - If the TLS lookup misses (page not found in this thread's heap), consult
     `range_registry`. If the faulting address is in another isolate's live
     (committed) page, queue it in `pending_queue` and unprotect the page so the
     write can proceed.
   - The owning isolate claims pending pages at its next `GC_initiate_gc`,
     writing them to its own TLS dirty bitmap.

4. **CMakeLists.txt:** Change Linux + GC_THREAD_ISOLATE from uffd-only
   (`-DNO_MPROTECT_VDB=1 -DUFFDWP_VDB=1 -DNO_SOFT_VDB=1`) to uffd-first +
   mprotect fallback. Do NOT define `NO_MPROTECT_VDB` or `NO_UFFDWP_VDB` —
   let `GC_dirty_init()` try uffd first and fall back to mprotect at runtime.
   Rationale: Tizen app sandbox blocks uffd; forcing uffd-only would leave
   incremental GC silently disabled. Add `-DNO_GWW_VDB` and `-DDONT_PROTECT_PTRFREE=1`.

5. **Registry cleanup on `GC_deinit` (vdb_isolate.c + misc.c):**
   Add `GC_isolate_vdb_deinit()` called from `GC_deinit()` (alongside
   `GC_dirty_deinit()`). It calls `delete_range_locked()` (deletion counterpart
   of `mark_range_locked()`) to remove this thread's heap sections from
   `range_registry`, and drops any `pending_queue` entries within those ranges.
   Must run while `GC_heap_sects`/`GC_n_heap_sects` still describe this thread's
   own heap sections.

**Reference:** `git diff 6fffddfb..efaa911a`
**Commits:** `7c45d3d9`, `efaa911a` (both new)

---

## F14. EAGER_SWEEP conditional enablement

**Depends on:** F1 (provides `ok_eager_sweep` field)

### What to do

F1 originally force-enabled eager sweep via `#define EAGER_SWEEP` at the top of
`reclaim.c`. This feature removes that and makes it per-obj_kind opt-in.

1. **reclaim.c:** Do NOT add `#define EAGER_SWEEP` at the top. (If applying F1
   + F14 together, simply skip the `#define` in F1.)

2. **`GC_reclaim_block` (reclaim.c):** In the condition that decides whether to
   enqueue the block for real reclaim work, add `|| ok->ok_eager_sweep`:
   ```c
   } else if (GC_find_leak_inner || !GC_block_nearly_full(hhdr, sz) || ok->ok_eager_sweep) {
   ```

3. **`GC_reclaim_unconditionally_marked` (reclaim.c):** Change the skip
   condition so blocks with `ok_eager_sweep` are also swept:
   ```c
   if (NULL == rlp)
       continue;
   if (!ok->ok_mark_unconditionally && !ok->ok_eager_sweep)
       continue;
   ```

4. **`GC_enumerate_reachable_objects_inner` (reclaim.c):**
   - Add `GC_is_enumerate_reachable_objects` flag to `struct _GC_arrays` (gc_priv.h):
     `GC_bool _is_enumerate_reachable_objects;` with macro
     `#define GC_is_enumerate_reachable_objects GC_arrays._is_enumerate_reachable_objects`
   - Before enumeration: set the flag TRUE, call `GC_gcollect()` (updates mark
     status), then `GC_reclaim_all((GC_stop_func)0, FALSE)` (flushes dead objects),
     then set the flag FALSE.
   - Wrap the enumeration body in `GC_disable()` / `GC_enable()`.
   - In `GC_start_reclaim()`: if `GC_is_enumerate_reachable_objects` is set,
     call `GC_reclaim_all()` after `GC_apply_to_all_blocks()`.

**Reference:** `git diff efaa911a..2aad00c0 -- reclaim.c include/private/gc_priv.h`
**Commits:** `2aad00c0` (new)

---

## F15. Misc new features

**Depends on:** F9 (F15b needs GCUtil.h for `<gc/gc_disclaim.h>` include)

### What to do

#### F15a. Fix `__stack_base__` declaration (gcconfig.h)

`__stack_base__` is a linker script symbol whose *address* is the initial stack
pointer. Declaring it as `extern void *__stack_base__` is wrong on bare-metal
ARM: the compiler dereferences it, reading 4 bytes from the symbol's address
instead of using the address itself.

Fix: `extern char __stack_base__[];` — array types have no implicit
dereference; the array-to-pointer decay yields the symbol's address directly.

#### F15b. Implement `GC_finalized_atomic_malloc` (fnlz_mlc.c + gc_priv.h + gc_disclaim.h + GCUtil.h)

1. **fnlz_mlc.c:** In `GC_init_finalized_malloc()`, register a new obj kind:
   `GC_finalized_ptrfree_kind = GC_new_kind_inner(GC_new_free_list_inner(), GC_DS_LENGTH, FALSE, TRUE);`
   Register `GC_finalized_disclaim` for it.

2. **fnlz_mlc.c:** Implement `GC_finalized_atomic_malloc(size_t lb, const struct GC_finalizer_closure *fclos)`:
   - Share the closure storage helper with `GC_finalized_malloc`, selecting
     `GC_finalized_ptrfree_kind` instead of the normal kind.
   - Use F30's untagged tail closure and return the allocation base on all
     targets, including native 32-bit and native 64-bit builds. Do not
     reintroduce prefix displacement registration.
   - Dirty the actual closure slot and retain `REACHABLE_AFTER_DIRTY(fc_p)`.

3. **gc_priv.h:** Add `_finalized_ptrfree_kind` field to `struct _GC_arrays`
   with `#define GC_finalized_ptrfree_kind GC_arrays._finalized_ptrfree_kind`.

4. **gc_disclaim.h:** Add `GC_finalized_atomic_malloc` declaration.

5. **GCUtil.h:** Add `#include <gc/gc_disclaim.h>`.

#### F15c. `GC_EVENT_MARK_ABANDON` event (gc.h + alloc.c)

1. **gc.h:** Add `GC_EVENT_MARK_ABANDON` to the `GC_EVENT_TYPE` enum, between
   `GC_EVENT_MARK_END` and `GC_EVENT_RECLAIM_START`.
2. **alloc.c:** In `GC_stopped_mark()`, when `abandoned_at > 0` (incremental
   mark is abandoned), call `GC_on_collection_event(GC_EVENT_MARK_ABANDON)` if
   `GC_on_collection_event` is set. Replaces the existing `/* TODO: Notify
   GC_EVENT_MARK_ABANDON. */` comment.

**Reference:** `git diff 2aad00c0..HEAD`
**Commits:** `1a8009ec`, `55d854fe`, `c70e1ae0` (all new)

---

#### F15d. `GC_finalized_kind` must register with `mark_unconditionally=FALSE` (fnlz_mlc.c)

### What to do

**fnlz_mlc.c, `GC_init_finalized_malloc()`:** change the disclaim registration
for the plain (non-atomic) kind from:

```c
GC_register_disclaim_proc_inner(GC_finalized_kind, GC_finalized_disclaim, TRUE);
```

to:

```c
GC_register_disclaim_proc_inner(GC_finalized_kind, GC_finalized_disclaim, FALSE);
```

Leave `GC_finalized_ptrfree_kind`'s registration (F15b) untouched -- it is
pointer-free, so `mark_unconditionally` is a no-op there either way.

### Why this matters

Per `docs/disclaim_guide.md` §7, `mark_from_all`/`mark_unconditionally` should
only be `1` when the disclaim callback itself dereferences another GC object
that must still be valid at disclaim time. Every `GC_finalized_malloc()` caller
in this tree (`src/intl/Intl*.cpp`, `src/runtime/Temporal*Object.cpp`) only
closes a native ICU handle stored inline in the object -- none needs that
guarantee -- so upstream's hardcoded `TRUE` buys nothing here and is pure risk.

The risk is not hypothetical. `mark_unconditionally=TRUE` + `GC_DS_LENGTH`
(conservative whole-object scan) means a *garbage* object of this kind still
gets its entire memory treated as strong references, including whatever its
own property storage holds -- so a plain user script:

```js
let d = new Intl.DateTimeFormat();
d.self = d;
d = null;
```

resurrects `d` forever: the forced scan of the dead object finds the `self`
slot pointing back at itself and marks it reachable again, every single GC
cycle, with no diagnostic (this path does not go through `GC_finalize()`'s
ordinary finalizer cycle-`WARN`; disclaim+`mark_unconditionally` has no such
safety net). This is the exact same immortal-object-pair shape as the
Escargot-side `ByteCodeBlock`/`BackingStore` mark-proc leaks fixed in the
`perf` branch around 2026-08 -- there the fix was per-field gating on
`GC_is_marked()`, but here it is simpler: nothing in this kind's disclaim
closures needed the guarantee in the first place, so just turn it off.

`GC_finalized_disclaim()` itself does not depend on `mark_unconditionally` --
it is invoked from the ordinary disclaim/reclaim path regardless -- so
finalization (native handle cleanup) is unaffected by this change.

### Verification

`test/cctest/testleak.cpp`, `LeakCheck.IntlFinalizedMallocSelfCycle` (Escargot
tree, not upstream bdwgc): repeatedly runs the `d.self = d` script above on a
shared VM/context and asserts GC heap size does not grow. Fails before this
change, passes after.

**Commits:** (this fix, applied directly on top of whatever branch needs it)

---

## F16. Raise MAXOBJKINDS under SMALL_CONFIG

**Depends on:** nothing (independent)

### What to do

**gc_priv.h:** `MAXOBJKINDS`'s `SMALL_CONFIG` branch defines it as 16, versus 24
for a normal (non-debug) build. Escargot registers several custom typed-GC
kinds on top of BDWGC's own built-in kinds (e.g. BackingStore, ByteCodeBlock —
see F9/F15's finalizer work and later Escargot-side history), and 16 isn't
enough headroom once those stack up. Collapse the `SMALL_CONFIG` distinction
so both the small and normal configs get 24, keeping `GC_DEBUG` at 32:

```c
/* Object kinds. */
#ifndef MAXOBJKINDS
#  ifdef GC_DEBUG
#    define MAXOBJKINDS 32
#  else
#    define MAXOBJKINDS 24
#  endif
#endif
```

**Reference:** `git diff 0daf8a4f4^..0daf8a4f4` (the original SMALL_CONFIG=16
commit, on a different branch, before this fix)
**Commits:** (this fix, applied directly on top of whatever branch needs it)

---

## F17. `GCUTIL_NOSYS_BAREMETAL` CMake option (Samsung-custom CMake delta)

**Depends on:** nothing (independent)

### What to do

**CMakeLists.txt:** Add an `OPTION(GCUTIL_NOSYS_BAREMETAL ... OFF)`. When ON,
replace the hosted `FILE(GLOB GCUTIL_BDWGC_SRC *.c)` + `Allocator.cpp
LeakChecker.cpp` with a curated 21-file `.c` list (allchblk, alloc,
backgraph, blacklst, checksums, dbg_mlc, dyn_load, finalize, fnlz_mlc,
headers, mach_dep, malloc, mallocx, mark, mark_rts, misc, new_hblk, os_dep,
ptr_chck, reclaim, typd_mlc) + `Allocator.cpp LeakChecker.cpp
gc_badalc.cpp` (no `gc_cpp.cpp`: its only content is the *global*
`::operator new`/`delete` override, unneeded by Escargot and conflicting
with NuttX's `libsupc++.a` at link time), and replace the hosted
GNU/Clang/AppleClang define block (`HAVE_DLADDR`, `USE_MMAP`,
`HAVE_PTHREAD_GETATTR_NP`, ...) with a NOSYS-specific set (`NOSYS`,
`SMALL_CONFIG`, `GC_NOT_DLL`, `GC_NO_SIGHANDLER`, `NO_GETENV`, `NO_CLOCK`,
`GC_NEW_ABORTS_ON_OOM`, `GC_DISABLE_INCREMENTAL`, `IGNORE_DYNAMIC_LOADING`,
`DONT_USE_MMAP`, `GC_NO_DLOPEN`, `GC_ATOMIC_UNCOLLECTABLE`,
`ENABLE_DISCLAIM`, plus a caller-supplied `GCUTIL_INITIAL_HEAP_SIZE`).
Leave `GCUTIL_ENABLE_THREADING` alone (callers targeting bare metal simply
don't set it). This lets an RTOS/bare-metal port `add_subdirectory()` this
project directly (producing the same `gc-lib` target as the hosted build)
instead of hand-copying its source list/defines, matching the reuse
pattern Escargot's own top-level `CMakeLists.txt` already uses for the
main engine on those ports. Defaults OFF, so every hosted platform
(Linux/Darwin/Windows/Android/Tizen) is unaffected.

**Commits:** (this fix, applied directly on top of whatever branch needs it)

---

## F18. `GC_push_marked` must honour `GC_DS_PROC` descriptors

**Depends on:** F1 (custom mark procs). Only *observable* together with F4
(32-bit address mode), but the fix is correct independently of it.

### What to do

**mark.c, `GC_push_marked()`:** The function dispatches on the object's granule
count and, when `USE_PUSH_MARKED_ACCELERATORS` is enabled, routes 1/2/4-granule
blocks to `GC_push_marked1/2/4`. Those accelerators ignore `hhdr->hb_descr`
entirely and conservatively scan every word of each marked object. That is a
safe *superset* for `GC_DS_LENGTH` and `GC_DS_BITMAP` descriptors, but it is
**wrong for `GC_DS_PROC`**: a mark procedure exists precisely because its
referents cannot be recovered by plain word-at-a-time scanning. Under F4 the
Escargot kinds store 32-bit compressed pointers packed two per machine word, so
the accelerated path sees no pointers at all and the referents are never marked.

Gate the accelerators on the descriptor tag so `GC_DS_PROC` blocks fall through
to the general `default:` path (which pushes each marked object with
`hhdr->hb_descr`, correctly re-invoking the mark procedure).
`BYTES_TO_GRANULES(sz)` is never 0 for a real object, so 0 reliably selects
`default`:

```c
  GC_objects_are_marked = TRUE;
  switch ((hhdr->hb_descr & GC_DS_TAGS) == GC_DS_PROC
              ? 0
              : BYTES_TO_GRANULES(sz)) {
```

### Why this matters

`GC_push_marked` is reached from two places, so this silently under-marks in
normal operation — it is not an edge case:

1. **Mark stack overflow recovery.** `GC_signal_mark_stack_overflow()` discards
   `GC_MARK_STACK_DISCARDS` already-marked-but-unscanned entries and sets
   `GC_mark_state = MS_INVALID`; correctness then depends on the full re-scan of
   all marked objects going through `GC_push_marked`.
2. **Incremental GC dirty-page re-scan** (`GC_push_next_marked_dirty`), which
   runs every cycle even with no overflow.

Symptom seen in Escargot (2026-07): a live fast-mode `ArrayObject`'s
`EncodedSmallValueVectorKind` element buffer is 32 bytes = 2 granules, so after
a mark stack overflow its `NumberInEncodedValue` element boxes were never
marked, were reclaimed, and got reused by a `StringBuilder` allocation; the
interpreter's `GetObject` fast path then loaded string bytes as a `Value` and
crashed in `unaryTypeof`. `ArrayObject` itself (48 bytes = 3 granules) escaped
only because 3 is not an accelerated case.

### Verification

`test/vendortest/Escargot/new-es/top-level-await-in-class-ctor.js` (run after
`assert.js`) reproduces deterministically in a release x64 build with the
default mark stack size. Useful knobs while bisecting: `GC_PRINT_STATS=1` shows
`Mark stack overflow` lines, and `GC_INITIAL_HEAP_SIZE=2000000000` or
`GC_FREE_SPACE_DIVISOR=1` makes the failure disappear by changing GC timing.
After the fix the test passes with overflows still occurring.

**Commits:** (this fix, applied directly on top of whatever branch needs it)

---

## F19. Getter for the plausible heap bounds (cross-module mark procs)

**Depends on:** F10 (`GC_least_plausible_heap_addr` /
`GC_greatest_plausible_heap_addr` only become thread-local there).

### What to do

**include/gc/gc_mark.h:** Split the bounds check out of `GC_MARK_AND_PUSH` into
a new `GC_MARK_AND_PUSH_BOUNDED(obj, msp, lim, src, least, greatest)` macro and
define `GC_MARK_AND_PUSH` in terms of it, so the predicate has one definition.
Declare the new getter:

```c
GC_API void GC_CALL GC_get_plausible_heap_bounds(void ** /* `least` */,
                                                 void ** /* `greatest` */)
    GC_ATTR_NONNULL(1) GC_ATTR_NONNULL(2);
```

**alloc.c:** Define it next to the two variables. No locking — they are read
without the allocator lock everywhere else too, and a mark procedure already
runs with the lock held (taking it here would deadlock).

### Why this matters

`GC_MARK_AND_PUSH` reads the two bound variables directly, and F10 makes them
`__declspec(thread)` on MSVC. **Windows cannot `dllimport` thread-local data**,
so any embedder that writes a custom mark procedure (Escargot's
`WeakMapObject::markEphemerons`) fails to link against a gc-lib DLL. Building
gc-lib as a static library instead is *not* a fix: gc-lib is linked `PUBLIC`
into escargot, so a static collector is duplicated into every consumer of a
shared escargot, and under F10 each module then has its own thread-local
`GC_arrays`/`GC_obj_kinds`/heap. Whichever module runs `GC_init()` first, the
other one marks against an all-zero `GC_obj_kinds` — on the same thread. Two
collectors in one process is a far worse failure than a link error.

A client fetches the bounds once before its marking loop:

```c
void *least, *greatest;
GC_get_plausible_heap_bounds(&least, &greatest);
for (...) {
  msp = GC_MARK_AND_PUSH_BOUNDED(obj, msp, lim, src, least, greatest);
}
```

That is also *faster* than the original macro, which re-reads two TLS variables
(`_tls_index` load, TEB dereference, indexing) on every iteration.

### Hoisting the bounds is safe

The two variables are assigned in exactly two places, both on the heap-growth
path: `GC_add_to_heap()` and `GC_expand_hp_inner()` (alloc.c). No heap section
is added while a mark procedure runs (the allocator lock is held; mark stack
growth goes through `GC_scratch_alloc`, which does not touch these), and under
F10 the heap is per-thread, so no other thread can widen them either. bdwgc
itself does the same hoist internally — `GC_push_all_eager()`,
`GC_push_all_stack()` and friends cache them into `least_ha`/`greatest_ha`
locals and `#define` over the names for the loop body.

The bounds may only *widen*, and they do so between collections, so a client
must re-fetch them on every mark procedure invocation; caching them in a static
would eventually skip objects in a newly added heap section, i.e. drop live
objects.

### Verification

- `grep -n 'plausible_heap_addr' include/gc/gc_mark.h` — only the variable
  declarations and the getter; no consumer outside the library reads them.
- On a shared-library build, the collector must be exactly one module:
  `nm -D`/`dumpbin /exports` should show `GC_init` in gc-lib only, not in the
  library that embeds it.

**Commits:** (this fix, applied directly on top of whatever branch needs it)

---

## F20. Header cache optimization

**Depends on:** nothing (independent)

### What to do

1. **`include/private/gc_hdrs.h`:**
   - Increase `HDR_CACHE_SIZE` to `64`.
   - Update `DECLARE_HDR_CACHE` and `INIT_HDR_CACHE` definitions. Under single-thread (non-`PARALLEL_MARK`) configurations, use the global `GC_hdr_cache` without zero-clearing it per call to maximize hit rates and eliminate initialization overhead.
   - For `PARALLEL_MARK` configurations, fall back to a per-call local `hdr_cache` array initialized with `BZERO` to avoid thread contention and cache ping-pong.

2. **`allchblk.c`:**
   - Call `GC_INVALIDATE_HDR_CACHE()` in `GC_freehblk(struct hblk *hbp)` to invalidate the cache when a block is freed.

3. **`headers.c`:**
   - Call `GC_INVALIDATE_HDR_CACHE()` in `GC_install_header()`, `GC_install_counts()`, `GC_remove_header()`, and `GC_remove_counts()` to keep the global cache coherent when block-to-header mappings change.

### Verification

Ensure that under single-thread configurations, the global cache survives across calls and is correctly invalidated upon block mapping changes.

---

## F21. Simplify custom mark procedures

**Depends on:** F1 (custom mark procs)
**Provides for others:** `GC_mark_and_push_ptrs`

### What to do

1. **`include/gc/gc_mark.h`**:
   - Remove obsolete APIs: `struct GC_mark_custom_result`, `GC_get_next_pointer_proc`, `GC_get_sub_pointer_proc`, `GC_mark_and_push_custom_iterable`, and `GC_mark_and_push_custom`.
   - Add new `struct GC_mark_pair` and declare `GC_mark_and_push_ptrs`.

2. **`mark.c`**:
   - Remove implementations of `GC_mark_and_push_custom_iterable` and `GC_mark_and_push_custom`.
   - Implement `GC_mark_and_push_ptrs` which processes an array of `GC_mark_pair` using the plausible heap bounds.

### Verification

Ensure both the library and client code compile with the simplified mark APIs.

---

## F22. Dynamic descriptor update API

**Depends on:** nothing (independent)
**Provides for others:** `GC_change_kind_descriptor`

### What to do

1. **`include/gc/gc_mark.h`**:
   - Declare `GC_change_kind_descriptor` and `GC_change_kind_descriptor_inner` to allow dynamically modifying an object kind's GC descriptor.

2. **`misc.c`**:
   - Implement `GC_change_kind_descriptor` and `GC_change_kind_descriptor_inner`. They change the specified object kind's descriptor and update the descriptor field (`hb_descr`) of all currently allocated blocks matching that kind.

### Verification

Ensure dynamic descriptor changes successfully propagate to existing block headers without race conditions.

---

## F23. Debug support for explicitly typed allocation in GCUtil

**Depends on:** F9 (GCUtil wrapper)

### What to do

1. **`include/GCUtil.h`**:
   - Under `GC_DEBUG`, declare `GC_malloc_explicitly_typed_debug_hook` and override `GC_MALLOC_EXPLICITLY_TYPED` macro to invoke the debug hook.

2. **`Allocator.cpp`**:
   - Update `GC_malloc_explicitly_typed_hook` to dispatch to `GC_malloc_explicitly_typed_debug_hook` under `GC_DEBUG`.
   - Implement a dynamic custom object kind (`s_explicit_debug_kind`) that utilizes `GC_explicit_debug_mark_proc` as its mark procedure.
   - In `GC_explicit_debug_mark_proc`, skip the debug header to locate the user pointer, load the trailing `GC_descr` from the end of the object, and mark its references using `GC_ms_push_obj_descr`.
   - In `GC_malloc_explicitly_typed_debug_hook`, allocate using `GC_debug_generic_malloc` with the total size including trailing descriptor space, store the descriptor at the end, and return the allocated address.

### Verification

Compile GCUtil under `GC_DEBUG` configuration, and verify that GC_MALLOC_EXPLICITLY_TYPED allocations under debug mode correctly preserve and process explicit type descriptors during marking.

---

## F24. Block-allocation GC trigger: net allocation, heap-scaled budget

**Depends on:** F1 (this reshapes the trigger F1 step 5 introduces)

### What to do

1. **`GC_adj_bytes_allocd()` (alloc.c + gc_priv.h):** change it from `STATIC`
   to `GC_INNER` and declare it in gc_priv.h, so the block allocator can weigh
   the same quantity `GC_should_collect()` does.

2. **`GC_should_collect_before_hblk_alloc()` (alloc.c + gc_priv.h):** add this
   predicate immediately after `GC_should_collect()`, and declare it in
   gc_priv.h. It returns `FALSE` under `GC_incremental` or
   `GC_disable_automatic_collection`, and otherwise reports whether
   `GC_adj_bytes_allocd()` exceeds
   `max(MIN_BYTES_SINCE_GC_BEFORE_COLLECT, GC_heapsize / divisor)`.
   `MIN_BYTES_SINCE_GC_BEFORE_COLLECT` is 10 MB and
   `DEFAULT_ALLOCHBLK_COLLECT_DIVISOR` is 3; both are `#ifndef`-guarded so a
   build can override them. A divisor of zero selects the fixed floor alone.

3. **`GC_allochblk()` (allchblk.c):** replace F1's inline threshold test with a
   call to the predicate. Keep `GC_ASSERT(I_HOLD_LOCK())` *above* the
   `GC_gcollect_inner()` call -- F1 had it below, asserting the lock only after
   already running a whole collection under it.

4. **Knob (alloc.c + gc.h + misc.c):** `GC_set_allochblk_collect_divisor()` /
   `GC_get_allochblk_collect_divisor()`, declared in gc.h, plus a
   `GC_ALLOCHBLK_COLLECT_DIVISOR` environment override read in `GC_init()`
   alongside the other divisor knobs.

### Why this matters

F1's trigger weighed `GC_get_bytes_since_gc()`, which is plain
`GC_bytes_allocd` -- the one allocation counter that deliberately never
decreases. `GC_free()`, sweeping and finalization all credit `GC_bytes_freed`,
`GC_bytes_dropped` and `GC_finalizer_bytes_freed` instead, and only
`GC_adj_bytes_allocd()` nets them out. Two consequences: a workload that
recycles a steady amount of memory trips the threshold over and over with
nothing to reclaim, and allocation served from the free lists -- which needs no
new block at all -- counts toward a budget whose stated purpose is to limit
fragmentation before taking a *new* block.

The threshold was also a fixed 10 MB regardless of heap size, so a heap ten
times larger paid ten times as many collections for the same amount of
allocation, each of them more expensive than on the smaller heap, since the
work of a mark phase follows the size of the live set.

Separately, because this path bypasses `GC_should_collect()` entirely, it
ignored `GC_disable_automatic_collection`: a client that had switched automatic
collection off still got full collections from the block allocator.

### Verification

Raspberry Pi 5, arm32, performance governor, ASLR off, isolated core, runs
alternated between the two binaries and averaged over two passes. Against F1's
trigger:

```
                 F1 trigger    this feature
Octane              1814          1828        +0.8%
Octane max RSS    71,292 kB     71,606 kB     +0.4%
Web Tooling          0.795         0.955     +20.1%  (geomean, runs/s)
WT max RSS       192,750 kB    210,086 kB     +9.0%
```

Octane is the guardrail here and the Web Tooling Benchmark is what the change
is for: Octane's peak heap is unchanged, while the allocation-heavy suite
trades 9% of peak heap for a fifth more throughput.

The divisor was chosen by sweeping 0, 8, 4 and 1 over both suites. Two effects
separate cleanly. The counter change alone (divisor 0, fixed floor) is worth
several percent on the Web Tooling Benchmark at no cost in peak heap. Scaling
the budget is worth much more, but only up to a point: by divisor 1 the trigger
is effectively disabled, Octane's peak heap grows by more than half, and the
Web Tooling result becomes unstable from pass to pass, since nothing bounds
where the heap is when a collection finally happens. Divisor 4 was the largest
budget measured that left Octane's peak heap unchanged and reproduced across
passes.

Retuned to 3 alongside F25: once `GC_allochblk()` tries the free lists (and
coalescing) before ever collecting, a divisor of 4 let more net allocation
accumulate before the fallback collect fired. Re-measured on the same Pi rig
together with F25; 3 was the value that kept both suites within F24's original
bounds. Re-measure both suites, peak heap included, before moving it again.

**Commits:** (this change)

---

## F25. Coalesce adjacent free blocks before collecting

**Depends on:** F24 (shares `GC_should_collect_before_hblk_alloc()` and the
collect-divisor knob; retunes its divisor)

### What to do

1. **`GC_allochblk()` (allchblk.c):** split the free-list search out into a
   new `GC_allochblk_from_free_lists()` -- exact-match lookup, then the
   split-eligible larger lists, unchanged from F1/F24's logic. `GC_allochblk()`
   itself becomes a three-step driver: search the free lists first; on
   failure, under `USE_MUNMAP`, try to coalesce adjacent free blocks and
   retry the search once; only if that also fails, run
   `GC_should_collect_before_hblk_alloc()` / `GC_gcollect_inner()` and retry
   the search a final time. F1/F24 collected (when due) *before* ever
   searching the free lists, and searched only once.

2. **`GC_merge_free_blocks_for_alloc()` (allchblk.c, new, `USE_MUNMAP`-only):**
   walk the free-list buckets; for each free block, walk its immediately
   following free neighbors (the same adjacency `GC_merge_unmapped()` scans)
   accumulating size until either the chain covers the (aligned) requested
   size or a non-free/overflowing neighbor is hit. When a satisfying chain is
   found, merge only that chain via `GC_remove_from_fl`/`GC_add_to_fl`,
   normalizing mapped/unmapped state block-by-block the same way
   `GC_merge_unmapped()` does -- preferring to end up unmapped when any
   member of the chain already is, so the allocation path remaps only the
   part it actually consumes. Unlike `GC_merge_unmapped()`, stop at the first
   satisfying chain instead of coalescing every eligible pair in every list.

3. **`DEFAULT_ALLOCHBLK_COLLECT_DIVISOR` (alloc.c):** retuned from 4 to 3 (see
   F24's Verification for why).

### Why this matters

F1/F24 always collected first (when the net-allocation budget was exceeded)
without checking whether an existing free block -- or a splittable larger one
-- could already satisfy the request. Searching the free lists first avoids a
collection whenever the heap already has room, which is common right after a
prior collection freed a mix of block sizes.

Coalescing closes the remaining gap: adjacent free blocks that are each too
small individually, but whose sum would fit the request, previously forced
either a heap-growing collection or an OS-level heap expansion. Merging just
enough of that chain lets the allocation come from memory already owned by
the process, at the cost of a linear scan bounded by the chain actually
merged (not the whole free list, unlike `GC_merge_unmapped()`).

### Verification

Measured and verified on the same Raspberry Pi 5 rig/methodology as F24
(Octane + Web Tooling Benchmark, peak heap included, binaries alternated).
TODO: transcribe the actual run numbers into this section.

**Commits:** (this change)

---

## F26. Reserve an aligned 4-GiB cage for compressed pointers

**Depends on:** F4, F10

### What to do

1. **Per-isolate cage state (`include/private/gc_priv.h`, `misc.c`):** Add
   `GC_cage_base` and `GC_cage_next` to `GC_arrays`. Expose
   `GC_get_cage_base()` from `include/gc/gc.h` for use after `GC_init()`.
   Release the reservation with `GC_release_cage()` before clearing
   `GC_arrays` in `GC_deinit()`.

2. **Cage reservation (`os_dep.c`):** Require `USE_MMAP` in compressed mode.
   On first allocation, reserve 8 GiB with `mmap(PROT_NONE)`, select a
   4-GiB-aligned 4-GiB interval inside it, and unmap both unused ends.
   Leave its first page inaccessible so offset zero remains invalid.
   Commit requested pages sequentially with `mprotect()` and return `NULL`
   if the request would exceed the 4-GiB interval or protection fails.
   Unmap the entire cage on deinitialization. This replaces F4's POSIX
   low-address `MAP_32BIT` / `MAP_FIXED_NOREPLACE` search.

3. **Exact 32-bit roots (`include/gc/gc_mark.h`, `mark.c`):** The historical
   implementation used `GC_mark_pair_32bit` and `GC_mark_and_push_32bit()`.
   F33 removes that temporary-pair API. For the current end state, implement
   F32's shared bitmap descriptors and F33's direct range scanner instead;
   do not restore the removed public types or functions.

4. **Conservative roots (`mark.c`):** Inspect both halves of each 64-bit
   stack word and Darwin register value. For candidate compressed offsets,
   add the cage base before pushing. Retain the normal full-width pointer
   scan as well.

### Verification

Build and run the compressed-pointer Escargot tests on Linux, Darwin, and
Android with the matching GCutil commit. Check that heap growth at the cage
limit returns an allocation failure, and that deinitialization releases the
reservation. Keep the non-compressed GC path covered by its existing tests.

**Commits:** `c51faaa6` (implementation), (this change)

---

## F27. Track GC allocations in Valgrind Massif

**Depends on:** F9

### What to do

1. **Allocation wrappers (`include/GCUtil.h`):** Under `ESCARGOT_VALGRIND`,
   wrap the GC allocation macros for normal, atomic, uncollectable, typed,
   kind-specific, and reallocating allocations. Report the requested size
   with `VALGRIND_MALLOCLIKE_BLOCK` after a successful allocation. For an
   in-place realloc, report `VALGRIND_FREELIKE_BLOCK` before registering the
   replacement block at its new size.

2. **Collection and explicit free (`allchblk.c`):** Under both
   `VALGRIND_TRACKING` and `ESCARGOT_VALGRIND`, call
   `VALGRIND_FREELIKE_BLOCK` from `GC_free_profiler_hook()`. Keep this in the
   collector's free path so both explicit frees and reclaimed objects leave
   Massif's allocation table.

3. **Statistics registry (`Allocator.cpp`):** Remove the old Valgrind block
   annotations from `registerGCAddress()` and `unregisterGCAddress()`.
   They only cover allocations registered for Escargot statistics and would
   double-count allocations once the GC macros are wrapped.

### Verification

Build Escargot with `ESCARGOT_VALGRIND` and `VALGRIND_TRACKING` enabled and
run a Massif sample that allocates, reallocates, explicitly frees, and lets
GC reclaim objects. Confirm that the allocation and free events balance and
that profiling no longer depends on statistics finalizers.

**Commits:** `6ccb0478` (implementation)

---

## F28. Discard pending scans of explicitly freed large objects

**Depends on:** nothing (uses the existing collector mark stack)

### What to do

1. **Large explicit free (`malloc.c`, `GC_free_internal()`):** Before
   `GC_freehblk()` releases a large object's blocks, check whether a
   collection is in progress. If so, remove mark-stack entries whose
   `mse_start` is in `[base, base + hhdr->hb_sz)`. Compact the stack by
   replacing each matching entry with its last entry, then recheck that
   replacement before advancing. Preserve all other pending marking work.

2. **Keep the allocator lock held:** Incremental marking is paused while
   the mutator runs this explicit-free path. Update `GC_mark_stack_top`
   before releasing the blocks, so later allocations cannot reuse storage
   still referenced by a queued scan. Keep the small-object free-list path
   unchanged; its block header and object kind remain valid.

A queued custom mark procedure can outlive a vector buffer freed between
incremental marking slices. The freed blocks may then be coalesced or
reallocated for another object. Running the old descriptor can pass an
interior address to `GC_size()` and dereference a forwarding header as a
real header, or scan the replacement object using the wrong layout. Do not
work around this by accepting interior addresses in `GC_size()`; remove the
obsolete marking work when the original object is explicitly freed.

### Verification

Run Release Web Tooling Benchmark with incremental GC, including jshint,
and require all selected benchmarks and the final geometric mean to
complete. Cover both compressed and full-width pointer configurations.
Run the full Escargot CI-equivalent test suites on Linux i686 and amd64 to
check that ordinary collection and explicit-free paths still work.

**Commits:** `e29c7176` (implementation)

---

## F29. Use 8-byte granules for compressed 64-bit heaps

**Depends on:** F4

### What to do

1. **Public granule definition (`include/gc/gc_tiny_fl.h`):** When
   `ESCARGOT_USE_32BIT_IN_64BIT` is enabled and `GC_SIZEOF_PTR == 8`, set
   `GC_GRANULE_PTRS` to 1 and `GC_GRANULE_BYTES` to 8. Keep an explicitly
   supplied `GC_GRANULE_BYTES` override ahead of this branch. Otherwise
   retain the upstream two-pointer default: 8 bytes on 32-bit builds and
   16 bytes on full-width 64-bit builds.

2. **Collector/client ABI agreement:** Keep the selection in the public
   header, rather than only in private collector configuration. Both the
   collector and its clients must use the same compressed-pointer build
   flag and granule size. Changing it alters free-list and mark-bit layout;
   rebuild both sides together.

3. **Debug allocation overhead (`include/private/dbg_mlc.h`):** For
   `GC_GRANULE_BYTES == 8 && GC_SIZEOF_PTR == 8`, define
   `UNCOLLECTABLE_DEBUG_BYTES` as `sizeof(oh) + 2 * sizeof(GC_uintptr_t)`.
   Keep the original one-word addition for other configurations and retain
   the existing `DEBUG_BYTES` adjustment for `EXTRA_BYTES`. This keeps the
   debug overhead a multiple of 16, so a 16-byte payload such as Escargot's
   Int128 does not move into an odd-granule size class with only 8-byte
   alignment. Objects needing stronger alignment still require suitably
   aligned size classes; the compressed pointer tags themselves need 8.

The compressed heap's 4-byte slots do not require 16-byte allocation
rounding. Using 8-byte granules reduces padding for small objects and
buffers without changing the compressed slot representation.

### Verification

Run the full Escargot CI-equivalent test suites on Linux i686 and compressed
amd64. Check full-width 64-bit builds retain their default 16-byte granules.
Cover Debug allocation and GC tracing, including Temporal's Int128 payloads
with a direct 16-byte alignment check. On ARM64, verify that the engine and
collector both enable compressed pointers before comparing Octane and Web
Tooling Benchmark on the same pinned CPU.

**Reference:** `git diff e3c8edab..11759e9f -- include/gc/gc_tiny_fl.h include/private/dbg_mlc.h`
**Commits:** `11759e9f`

---

## F30. Store finalized closures at the allocation tail on all targets

**Depends on:** F15b. Apply this before the later four-byte heap-slot
marking changes; it does not depend on compressed bitmap descriptors.

### What to do

1. **Shared allocation (`fnlz_mlc.c`):** Keep both finalized kinds and
   `GC_init_finalized_malloc()` initialization. In every pointer mode,
   reserve one pointer word after the requested payload
   using saturating addition and allocate at least two pointer words.
   Obtain the allocation header and place the untagged closure at
   `base + hhdr->hb_sz - sizeof(ptr_t)`, after size-class rounding. Dirty that
   slot, including its page for large allocations, and retain
   `REACHABLE_AFTER_DIRTY(fc_p)`. Return the allocation base.

2. **Public layout (`include/gc/gc_disclaim.h`):** Set
   `GC_FINALIZED_MALLOC_USER_OFFSET` to zero on every target. Native 32-bit
   and native 64-bit builds use the same tail layout as compressed builds.
   The allocation base preserves the collector's granule alignment (8 bytes
   on native 32-bit, 16 bytes on native 64-bit, and 8 bytes on compressed
   64-bit). Rebuild the collector and all clients together for this ABI change.

3. **Reclaim (`GC_finalized_disclaim()`):** On all targets, read the same
   final allocation word and invoke the closure only when it is non-null.
   Sweeping and explicit free must clear this slot before a free-list object
   can be examined again. `GC_clear_block()` and the initialized-kind explicit
   free path already clear every word except the first free-list link; the
   two-word minimum keeps the closure out of that link for an empty payload.
   Remove the tagged-first-word test and closure flag definitions. Leave
   the normal/atomic kinds' `mark_unconditionally` settings unchanged.

4. **Displacements (`GC_init_finalized_malloc()`):** On all targets, omit
   the old user-prefix offset, `FINALIZER_CLOSURE_FLAG`, and
   `sizeof(oh) | FINALIZER_CLOSURE_FLAG` registrations. These registrations
   permit interior pointers into every GC kind, not just finalized objects.
   In the release 64-bit configuration, this removes offsets 8, 1, and 33.
   Native 32-bit likewise stops permitting the prefix and tagged-closure
   offsets; the debug header offset depends on pointer width and configuration.
   Do not retain or re-register them in native or debug builds.

5. **Escargot client (`ThreadLocal::initialize()`):** Register
   only `OtherPointerKind` and `NumberPointerKind`. Remove
   `GC_FINALIZED_MALLOC_USER_OFFSET + OtherPointerKind` entirely: with a
   canonical base pointer it duplicates `OtherPointerKind`; the old layout
   also permitted offset 12 globally.
   Retain the normal object and number tag registrations (4 and 2), leaving
   the compressed release valid-offset table at 0, 2, and 4.

Removing these global permissions prevents the corresponding false interior
roots in paths that check registered offsets. Conservative paths which allow
all interior pointers remain unchanged. Existing compressed scans may already
reject odd values, so do not infer that registrations 1 and 33 alone explain
previously observed leaks.

6. **Finalizer contract (`gc_disclaim.h`, `fnlz_mlc.c`):** Keep only
   `GC_finalization_proc proc` in `GC_finalizer_closure`; remove upstream's
   `cd` field. Invoke `fc->proc(obj, NULL)`, preserving the existing callback
   function type but providing no user data. Require immutable closures with
   static storage duration and non-NULL callbacks whose code remains loaded
   until all referring allocations have been reclaimed. Heap/stack closures
   are unsupported. Finalizers may release the object's native resources but
   must not rely on other GC-managed objects remaining valid. Remove the
   upstream heap-closure/referenced-object preservation promise from the
   header and retain F15d's `mark_unconditionally=FALSE` setting. This is a
   narrower API contract, not a lifetime fix for unsupported heap closures.

7. **Client compatibility and tests:** Change finalized closure initializers
   from `{ callback, nullptr }` (or `{ callback, NULL }`) to `{ callback }`.
   Apply this to Starfish, Escargot and Yarr when updating their GCutil pins;
   rebuild all clients because removing `cd` changes the closure ABI. Do not
   change `GC_register_finalizer` callback data or custom-kind
   `GC_register_disclaim_proc` semantics. Adapt `tests/disclaim.c` to static
   closures with NULL callback arguments and validate GC-managed children
   only while reachable. Encode `tests/typed.c` cases in static callbacks
   instead of user data, and update `tests/disclaim_bench.c` accordingly.

### Verification

Extend the existing `tests/typed.c` suite to cover normal and atomic finalized
allocations with empty, rounding-boundary, small-block, and large payloads.
Check canonical base pointers, 8-byte alignment, payload contents at callback
time, repeated collections, and no callback after explicit free. Keep obsolete
stack values from conservatively retaining the test allocations.

Run the finalized payload tests on native 32-bit, native 64-bit, and compressed
64-bit collectors. Run the full Escargot CI-equivalent suites on Linux i686
and compressed amd64, including RegExp/Yarr's `GC_finalized_atomic_malloc()`
callers. Probe valid interior offsets directly: 0, 2, and 4 remain accepted;
1, 8, 12, and 33 must
be rejected with interior-pointer checking enabled. Compare Octane and Web
Tooling Benchmark before and after on the same pinned ARM32 CPU for the native
32-bit change (and ARM64 for compressed-path changes), recording
fixed-work average/maximum RSS and CPU frequency with both binaries.

**Reference:** `git diff 11759e9f..2ea44640 -- fnlz_mlc.c include/gc/gc_disclaim.h tests/typed.c`
**Commits:** `cb797222` (compressed layout), `2ea44640` (all pointer modes)

---

## F31. Reuse small free-block size classes before collecting

**Depends on:** F24, F25

### What to do

In `GC_allochblk_from_free_lists()` (`allchblk.c`), retain the existing
incremental and finalizer-heavy branches which choose their own split limits.
In the ordinary branch, first obtain `split_limit` from
`GC_enough_large_bytes_left()`. If both `start_list` and `split_limit` are
below `UNIQUE_THRESHOLD`, raise `split_limit` to `UNIQUE_THRESHOLD` before
choosing the mapped/unmapped splitting mode and searching the free lists.

This lets small requests split available blocks in the exact-size classes
instead of withholding those classes for the large-allocation reserve. Large
requests still use the reserve policy. Preserve F25's order: free-list search,
optional coalescing, then collection and the final search.

### Verification

Exercise small requests with reusable free blocks after collection, and
large requests with the reserve still in effect. Run the existing Escargot
CI-equivalent suites on Linux i686 and compressed amd64; compare Octane and
Web Tooling Benchmark with fixed-work RSS on the same pinned ARM CPU.

**Reference:** `git diff 2ea44640..8d5842fd -- allchblk.c`
**Commits:** `8d5842fd`

---

## F32. Share bitmap descriptors for four-byte heap slots

**Depends on:** F1, F4, F20, F26

### What to do

1. **Public format (`include/gc/gc_typed.h`):** Under
   `ESCARGOT_USE_32BIT_IN_64BIT`, expose `GC_compressed_bitmap_descr` and the
   ordinary, enumerable and tagged descriptor constructors, the kind getter,
   and `GC_malloc_explicitly_typed_compressed()`. Bitmap bit `i` describes
   four-byte slot `i`, rather than native-word slot `i`. This format is for
   compressed 64-bit builds; objects must not contain native pointer fields.
   A zero slot is null. Descriptors become invalid after `GC_deinit()` and
   must be recreated after initialization. Do not pass these objects to
   `GC_realloc()` or `GC_reallocf()`.

2. **Shared descriptor and kind (`gc_priv.h`, `typd_mlc.c`):** Store object
   size, slot count, tagged-slot index, 32-bit tag mask, kind index and copied
   bitmap words in an atomic uncollectable descriptor. Validate pointer width,
   nonzero object size, slot bounds, bitmap presence and allocation overflow.
   A nonzero tag mask must fit in 32 bits and identify a marked bitmap slot.
   Create a zero-initialized kind with the descriptor as its fixed marking
   descriptor; enumerable variants enable eager sweep. Typed allocation
   requires a matching object size and this bitmap kind. Reuse descriptors
   for the same layout instead of allocating a kind for every object.

3. **Cached marking format (`gc_priv.h`, `allchblk.c`, `gc_pmark.h`):** Add
   `ok_compressed` to kinds and copy the bitmap format to a block-header flag
   during header setup. Encode that format in the low bit of mark-stack
   `mse_start`; leave `mse_descr` holding the shared descriptor. Use the
   existing header-cache lookup and inline the available mark-stack push,
   keeping the overflow helper. F33 extends this representation to two
   non-native formats; apply its final flag values and kind checks afterward.

4. **Bitmap scanning (`mark.c`, `typd_mlc.c`):** Remove the format bit before
   accessing the payload. Reconstruct each selected pointer using the upper
   32 bits of the allocation address and its four-byte slot. Clear the tag
   mask only on the specified tagged slot; ignore zero and odd values, then
   use the usual plausible-bound and displacement checks. Mask unused bitmap
   bits without shifting by the word width. Keep the single-word scan inline
   and move larger bitmaps to `GC_mark_compressed_bitmap_multi()`. Account for
   marking work and preserve the existing mark-stack overflow behavior.

5. **Weak links and finalization (`gc.h`, `finalize.c`):** Add compressed
   disappearing-link registration/unregistration and distinguish those links
   from native links. Clear exactly four bytes, including cleanup after a
   referent disappears, without overwriting the adjacent field. Normal
   finalization must push the cached format, and ignore-self finalization must
   honor the bitmap, tag mask and self-allocation bounds. Keep ordinary weak
   links on their native-width path.

6. **Explicit free (`malloc.c`):** In compressed builds, keep an explicitly
   freed small object marked while its block may await lazy reclamation.
   Otherwise sweep can insert the same object into the free list again.
   Preserve the clearing and free-list-link rules.

### Verification

Use the existing `tests/typed.c` cases for shared descriptors, masked slots,
zero/odd values, single- and multi-word bitmap boundaries, compressed weak
links with adjacent sentinel fields, explicit free/reuse and ignore-self
finalization. Cover large objects and mark-stack pressure. Run native-pointer
configurations as well as compressed 64-bit builds; also run the complete
Escargot suites on i686 and amd64 with matching collector/client headers.

**Reference:** `git diff 8d5842fd..dcf50456`
**Commits:** `dcf50456`

---

## F33. Scan consecutive four-byte slots directly

**Depends on:** F32

### What to do

1. **Public API and kind (`gc_mark.h`, `misc.c`):** Add `GC_new_kind_32bit()`
   for zero-initialized consecutive cage-offset slots, using a relocated
   `GC_DS_LENGTH` descriptor. Allocate through `GC_malloc_kind()` or
   `GC_generic_malloc()` without debug headers. Add `GC_push_32bit_range()`
   for a range inside a GC allocation: start and byte count are four-byte
   aligned, and a zero-length range leaves the stack unchanged. Callers must
   keep the allocation/range valid through marking.

2. **Format encoding (`gc_priv.h`, `allchblk.c`, `gc_pmark.h`):** Represent
   `ok_compressed` as 0 for native, 1 for bitmap and 2 for consecutive slots.
   Reserve header bits `COMPRESSED_BITMAP` (0x40) and `COMPRESSED_POINTERS`
   (0x80), with a combined format mask. Copy the kind format to the header,
   and encode it as low bits 1 or 2 of mark-stack `mse_start`. For bitmap
   objects `mse_descr` remains the shared descriptor; for ranges it is the
   byte length. Typed bitmap allocation must require format 1 exactly.

3. **Bounded range scan (`mark.c`):** Clear the range format bit and scan
   four bytes at a time. Reconstruct cage pointers from the allocation/range
   upper bits, ignore zero and odd slots, and retain normal heap bounds and
   displacement checking. Limit each pass to `PTRS_TO_BYTES(SPLIT_RANGE_PTRS)`;
   keep a tagged continuation and remaining byte count on the mark stack for
   longer ranges. Charge the scanned byte count to marking credit and keep
   the ordinary push/overflow behavior. Preserve F32's bitmap path.

4. **Other marking paths (`mark.c`, `finalize.c`):** Route reallocation and
   finalizer marking through the cached format. Ignore-self finalization scans
   all four-byte slots for the length kind and only selected slots for bitmap
   kinds, and excludes referents within the object itself. Keep both formats
   recognizable wherever objects enter the mark stack.

5. **Remove superseded API:** Delete `GC_mark_pair_32bit` and
   `GC_mark_and_push_32bit()` declarations and implementation, including the
   old batched temporary-pair path. Consecutive slots need no bitmap,
   per-object descriptor or client mark callback. F26's historical pair API
   is not part of the final rebase state.

### Verification

Use the existing `tests/typed.c` cases for length kinds and queued subranges,
including four-byte boundaries, empty ranges, long scans with continuations,
reallocation, explicit free and finalization. Keep bitmap coverage from F32.
Run the full Escargot suites on Linux i686 and compressed amd64, with the
matching client using direct ranges instead of the removed pair API.

**Reference:** `git diff dcf50456..fb865ca2`
**Commits:** `fb865ca2`

---

## F34. Respect collection policy at allocation and table-growth triggers

**Depends on:** F24

### What to do

1. **Block-allocation decision (`alloc.c`):** In
   `GC_should_collect_before_hblk_alloc()`, return false when `GC_dont_gc`
   is nonzero, alongside the existing incremental and automatic-collection
   disabling checks. Keep the lock requirement, net-allocation counter,
   scaled budget and F25/F31 free-list search order.

2. **Weak/finalizer table growth (`finalize.c`):** For the existing large-table,
   non-incremental pre-growth collection in `GC_grow_table()`, additionally
   require `!GC_dont_gc && GC_should_collect()`. When the ordinary policy
   requests collection, retain the existing unlock/collect/relock and retry
   behavior. Otherwise grow the table using its normal allocation path.
   Capacity pressure can include stale weak registrations, but occupancy
   alone does not establish that a collection can reclaim them. Metadata
   allocation still contributes to the ordinary collection budget.

3. **Keep heap-growth policy:** Do not add a recent-collection cooldown,
   first-growth allowance or blacklist-scan skip to `GC_should_collect()`
   or the heap-expansion bookkeeping. Heap growth can make a collection
   necessary even when the ordinary byte budget has not been reached.
   Preserve `GC_last_heap_growth_gc_no` updates. Such deferral experiments
   are excluded from the accepted change because they increased measured
   RSS; they must not be reintroduced as part of this rebase feature.

### Verification

Use existing tests to cover disabled/incremental collection and table growth
with both live and dead weak registrations. Confirm cleanup still follows
ordinary collections and that an adjacent compressed weak field is intact.
Run the complete Linux i686 and amd64 Escargot CI-equivalent suites. Keep
GC diagnostics separate from score runs; compare Octane and Web Tooling
Benchmark on the same pinned ARM CPU with fixed-work average and peak RSS.
Record the GC start path when evaluating any later heap-growth relaxation.

**Reference:** `git diff fb865ca2..074607a9 -- alloc.c finalize.c`
**Commits:** `074607a9`

---

## F35. Return excess mapped free pages after collection

**Depends on:** upstream `USE_MUNMAP` support; no custom feature dependency

### What to do

1. **Collection finish (`alloc.c`):** Keep the existing unmap pass after
   `GC_start_reclaim(FALSE)`. Retain the checks that unmapping is enabled
   (`GC_unmap_threshold > 0`) and that this is not the initialization
   collection (`GC_gc_no != 1`). Do not add a collection or change the
   configured threshold globally.

2. **Adaptive age threshold:** Start with `GC_unmap_threshold`. If mapped
   free block storage, `GC_large_free_bytes - GC_unmapped_bytes`, exceeds
   occupied block storage, `GC_heapsize - GC_large_free_bytes`, divided by
   the existing `GC_free_space_divisor`, use age threshold zero for this
   pass. Otherwise retain the normal collection-age delay. The divisor
   remains the collector's existing positive policy value.

3. **Return eligible ranges:** Call `GC_unmap_old()` once with that local
   threshold. Coalescing newly reclaimed blocks otherwise resets old free
   ranges' age, so fresh blocks can defer page return repeatedly. Threshold
   zero allows their return in the current collection. This releases all
   eligible free ranges when the budget is exceeded; it does not leave an
   exact budget-sized reserve. Preserve the platform alignment and region
   limits already enforced by the unmap implementation. On Linux this
   returns physical pages with `MADV_DONTNEED` while retaining reusable
   virtual address space.

4. **Keep allocation policy:** Do not pad the heap, relax collection
   triggers, change free-block splitting, or add persistent state/TLS.
   `GC_heapsize - GC_large_free_bytes` is occupied block storage, including
   free cells and fragmentation, not a count of live object bytes.

### Engine integration

`GC_get_heap_size()` excludes unmapped pages. Engine heuristics that use it
to determine a forced-collection threshold or repeat count can therefore
request more collections after this change, despite unchanged allocation.
Full reusable heap capacity includes `GC_get_unmapped_bytes()` as well.
Review native backing-store allocation pressure separately from collector
allocation counters; native ArrayBuffer bytes are outside the GC heap.
Do not hide an engine-forced GC increase by inflating collector memory.

### Verification

Use existing `gctest`, `realloc` and `typed` tests. Cover unmapping disabled,
initialization, mapped free storage below/above budget and allocation reuse
after page return. Compare full fixed-work Octane and Web Tooling Benchmark
with average/peak RSS and collection-caller traces; preserve score runs
separately from GC diagnostics. Recheck native ARM32/64 before generalizing
local results.

Local native x86-32 Octane, three fresh-process repetitions per condition,
showed median average RSS 63.114 -> 51.038 MiB (-19.13%) and peak RSS
112.730 -> 94.055 MiB (-16.57%). A later controlled round reproduced
average/peak reductions of 16.97%/17.99%. Gameboy collections increased
1 -> 3 and zlib 1-2 -> 6 with the unchanged engine policy; caller traces
identified the added events as explicit ArrayBuffer collections, not
allocator-triggered GC. One full-score pair was 2809 -> 2774 (-1.25%);
it is not a repeated-score or regression-free result. ARM and Web Tooling
Benchmark measurements for this feature remain outstanding.

**Reference:** `git diff 50bd4a9d..HEAD -- alloc.c`
**Commits:** `Return excess mapped free pages after collection` (this change)

---

## F36. Final runtime destruction before shared-library unload

**Depends on:** F10, F11, F12 and F13. Preserve F26's conditional cage release
when compressed pointers are enabled.

### What to do

1. **Explicit public operation (`gc.h` + `misc.c`):** Add
   `GC_destroy_runtime_for_shared_library_unload()`. The host must finish all
   collector use and stop all other collector-using threads before calling
   it, then `dlclose()` the library containing the private collector. The
   calling host thread may remain alive. Do not detect an embedding library's
   unload and finalize it automatically, and do not put potentially blocking
   teardown in a shared-library destructor. This operation does not unload a
   library or release heap mappings owned by the embedder.

2. **Separate normal and terminal lifetimes (`misc.c`):** Keep `GC_deinit()`
   as the ordinary per-collector shutdown operation. The new operation calls
   it, retires the process-wide hooks below, then sets a process-wide terminal
   flag. Reject another final destruction or any later `GC_init()` before its
   normal early return. A real unload and fresh load must replace that flag,
   static/TLS descriptors and cached offsets together; manually clearing an
   initialization flag cannot make descriptors from the old GC valid again.
   Escargot must retain the collector during ordinary `Globals::finalize()`
   and invoke this operation only through its separate
   `Globals::destroyRuntimeForSharedLibraryUnload()` after all finalization.

3. **Retire the optimization key (`misc.c`):** With
   `ENABLE_TLS_ACCESS_BY_PTHREAD_KEY`, delete `GC_arrays_pthread_key` only if
   its offset probe has created the key (`GC_tls_gc_array_offset != 0`). Do
   this at final library shutdown, never at an individual isolate's
   `GC_deinit()`, because other isolates can still use the process-wide key.
   Do not reset `pthread_once()` or permit same-mapping reinitialization.

4. **Complete VDB shutdown (`os_dep.c` + `gc_priv.h`):** Declare and implement
   `GC_dirty_deinit()` for every incremental configuration. For UFFDWP,
   retain a joinable monitor thread and close its stop pipe, then join it
   before clearing the owner's dirty pages or unmapping code. The monitor
   remains the sole owner that closes the real userfaultfd and pipe read end.
   For SOFT_VDB, close `clear_refs_fd` and `GC_pagemap_fd`; for PROC_VDB, close
   `GC_proc_fd`. Clear the corresponding descriptor fields. These resources
   must be retired even without `GC_THREAD_ISOLATE`.

5. **Retire process-wide fault hooks (`os_dep.c`):** Add
   `GC_dirty_destroy_for_shared_library_unload()`, called only after all
   collectors have shut down. Save complete previous POSIX fault actions
   when installing the mprotect handler. Restore them at final destruction
   only when the current action still points to our handler; do not overwrite
   a newer host handler. Preserve SIGBUS handling where configured and the
   Windows exception-filter path. Mach incremental GC cannot yet retire its
   exception monitor and must explicitly reject final library shutdown.

6. **Free shared registries (`vdb_isolate.c` + `vdb_isolate.h`):** Add
   `GC_isolate_vdb_destroy_for_shared_library_unload()`. After the ordinary
   per-isolate deinitializations, assert the range and pending counts are
   zero, then free and clear both arrays and capacities. Supply a no-op inline
   implementation when thread-isolated mprotect VDB is absent. Keep F13's
   per-isolate cleanup separate from this final process-wide release.

### Verification

The optional Linux target `gc_runtime_unload_test`, enabled only with
`GCUTIL_BUILD_UNLOAD_TEST=ON`, embeds the collector in a loadable module.
`python3 tests/runtime_unload.py <module.so>` runs 40 actual unload/reload
cycles on the live host thread. Cover typed allocations, normal/incremental
GC, rejection of initialization after final destruction, actual mapping
removal, native TLS-key reuse, and unchanged FD/thread counts. Alternate the
incremental request before initialization and assert a VDB is actually active.
Keep test-only environment manipulation in this optional module; add no
product debug/test switches. No additional GCutil CI workflow is required.

Local Linux runs passed 40 cycles each with threading disabled, threading
enabled and pthread-key TLS (120 total), exercising soft-dirty and userfaultfd
VDB. Escargot's separate integration regression passed 40 cycles each across
six GCC/Clang, static/shared, full/compressed-pointer and threading variants
(240 total), including forced mprotect VDB. It verifies JavaScript execution
and ordinary finalize/reinitialize on the same TID, mapping removal for both
embedding and engine DSOs, and recovery of fault handlers and resources. The
existing Escargot C++ suite passed 101 tests. Windows/Darwin execution and a
standalone run of the collector's full `test.sh` remain unverified locally.

**Reference:** `git diff b6909811..HEAD -- misc.c os_dep.c vdb_isolate.c include/gc/gc.h include/private/gc_priv.h include/private/gcconfig.h include/private/vdb_isolate.h CMakeLists.txt tests/runtime_unload.cpp tests/runtime_unload.py README.md`
**Commits:** `Add final collector shutdown and shared-library unload rebase rules`
(this feature; implementation and rebase documentation are kept in one commit).

---

## Already upstream (no reapply needed)

These historical hashes were cherry-picked into Samsung/gcutil but are already
reflected in current upstream bdwgc, so skip them entirely:
- `2ea9202ed`
- `f2e2aac0d` (matches the no-op in F6)
- `d3fd2d07b`
- `f52a8050` (partly)
- `d9f5df467` (matches the no-op in F6)

---

## Known follow-up work (not yet done)

- **Windows VirtualAlloc retry-loop** (F4 step 6): never compiled/tested
  (no Windows toolchain available).
- **F11 key-index hardening**: create `GC_arrays_pthread_key` from a library
  constructor so the glibc first-level-block limit becomes unreachable. Needs
  the key to become a plain global plus a separate "created" flag.
- **F11 concurrent TLS-probe test**: F36 covers single-host-thread
  unload/reload and key retirement. Concurrent first initialization and
  TLS_DTV_AT_TP coverage still need the dedicated test described in F11.
- **F36 Darwin incremental shutdown**: retire the Mach exception monitor
  before enabling final library destruction for that configuration.
- **Standalone GCutil `test.sh`:** running Escargot's CI-equivalent suites
  does not substitute for the collector's own standalone test script.
  Include that separate check in the next upstream-rebase validation.

---

## Workflow conventions

1. Start from the new upstream base.
2. For each feature F1–F36 (in dependency order):
   a. Read the "What to do" spec — understand the intent and end state.
   b. Find the equivalent location in the new upstream by content/context
      (not line numbers — they drift).
   c. Apply the change, adapting to the current code structure.
   d. Run `clang-format -i` on touched files.
   e. Verify `#if/#endif` balance for preprocessor-heavy files (os_dep.c bit us once).
   f. Compile-test (see per-feature verification steps).
   g. Commit as a single commit: `Apply feature <Fx>: <description>`.
3. If the spec is ambiguous, run the `git diff` command (listed per feature) on
   THIS branch to see the actual net change, or inspect individual commits.
4. If a feature conflicts heavily with the new upstream, fall back to the
   individual commit history (listed per feature) and reapply one-by-one.
5. Flag any deviation from the spec to the user in the chat response.
