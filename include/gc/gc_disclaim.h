/*
 * Copyright (c) 2007-2011 by Hewlett-Packard Company. All rights reserved.
 *
 * THIS MATERIAL IS PROVIDED AS IS, WITH ABSOLUTELY NO WARRANTY EXPRESSED
 * OR IMPLIED.  ANY USE IS AT YOUR OWN RISK.
 *
 * Permission is hereby granted to use or copy this program
 * for any purpose, provided the above notices are retained on all copies.
 * Permission to modify the code and to distribute modified code is granted,
 * provided the above notices are retained, and a notice that the code was
 * modified is included with the above copyright notice.
 */

#ifndef GC_DISCLAIM_H
#define GC_DISCLAIM_H

#include "gc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * This API is defined only if the library has been suitably compiled
 * (i.e. with `ENABLE_DISCLAIM` macro defined).
 */

/* Finalized allocations return their GC base; the closure follows the payload. */
#define GC_FINALIZED_MALLOC_USER_OFFSET ((size_t)0)

/**
 * Prepare the object kind used by `GC_finalized_malloc`.  Call it from
 * your initialization code or, at least, at some point before using
 * finalized allocations.  The function is thread-safe.
 */
GC_API void GC_CALL GC_init_finalized_malloc(void);

/** Type of a disclaim callback.  Called with the allocator lock held. */
typedef int(GC_CALLBACK *GC_disclaim_proc)(void * /* `obj` */);

/**
 * Register `proc` to be called on each object (of given `kind`) ready to be
 * reclaimed.  If `proc()` returns a nonzero value, the collector will not
 * reclaim the object on this collection cycle (`proc()` should not try to
 * resurrect the object otherwise); objects reachable from `proc()`
 * (including the referred closure object) will be protected from collection
 * if `mark_from_all` is nonzero, but at the expense that long chains of
 * objects will take many cycles to reclaim.  Any call to `GC_free()`
 * (or friends) deallocates the object (pointed by the argument) without
 * inquiring `proc()`.  Acquires the allocator lock.  No-op in the find-leak
 * mode.
 */
GC_API void GC_CALL GC_register_disclaim_proc(int /* `kind` */,
                                              GC_disclaim_proc /* `proc` */,
                                              int /* `mark_from_all` */);

/**
 * The finalizer closure used by `GC_finalized_malloc` and
 * `GC_finalized_atomic_malloc`.  The closure must have static storage
 * duration and remain unchanged while any allocation refers to it.
 */
struct GC_finalizer_closure {
  GC_finalization_proc proc;
};

/**
 * Allocate an object which is to be finalized by the given closure.
 * This uses a dedicated object kind with a disclaim procedure, and
 * is more efficient than `GC_register_finalizer` and friends.
 * `GC_init_finalized_malloc` must be called before using this.
 * The collector will reclaim the object during this collection cycle
 * (thus, `fc->proc()` should not try to resurrect the object).
 *
 * Unlike upstream bdwgc, this fork requires `fc` to have static storage
 * duration; stack-allocated and heap-allocated closures are unsupported.
 * The closure is retained by pointer, not copied, and must remain unchanged
 * while any allocation refers to it.  `fc->proc` must be non-NULL and its
 * code must remain loaded until all referring allocations are reclaimed.
 * There is no callback data field; `fc->proc(obj, NULL)` is invoked.
 * The finalizer runs with the allocator lock held and may release native
 * resources stored in the object.  It must not depend on other GC-managed
 * objects remaining valid, including objects referenced by the payload.
 * No additional GC reachability is provided for finalization; in particular,
 * garbage objects are not scanned to preserve their referenced objects.
 *
 * Note that `GC_size()` (applied to such allocated object) returns a value
 * slightly bigger than the specified allocation size.
 * The returned object is at least 8-byte aligned and is its own `GC_base()`.
 * The untagged finalizer closure is stored after the payload in the
 * allocation's last pointer word.
 * The disclaim procedure is not invoked in the find-leak mode.
 * There is no debugging variant of this allocation function.
 */
GC_API GC_ATTR_MALLOC GC_ATTR_ALLOC_SIZE(1) void *GC_CALL
    GC_finalized_malloc(size_t /* `size` */,
                        const struct GC_finalizer_closure * /* `fc` */)
        GC_ATTR_NONNULL(2);

/**
 * Like `GC_finalized_malloc`, but the payload is not scanned for pointers.
 * The same static-closure and finalizer restrictions apply;
 * neither the payload nor the closure keeps other GC objects alive.
 */
GC_API GC_ATTR_MALLOC GC_ATTR_ALLOC_SIZE(1) void *GC_CALL
    GC_finalized_atomic_malloc(size_t /* `size` */,
                               const struct GC_finalizer_closure * /* `fc` */)
        GC_ATTR_NONNULL(2);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
