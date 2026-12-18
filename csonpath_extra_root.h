/*
 * Extra roots: resolve $N path roots against a per-call JSON array.
 *
 * $ and $0 refer to the document root; $1..$256 refer to extra_roots[N-1]
 * (array index 0..255; larger indexes are rejected at compile time).
 * The csp_ wrappers below borrow a backend JSON array for the duration of one
 * call and reset it to CSONPATH_NULL afterwards.
 *
 * Include after a csonpath backend header (CSONPATH_FUNC must be defined).
 * The header also defines two overridable hooks for backends with an
 * exception mechanism:
 *   CSONPATH_EXCEPTION_OCCURRED()  non-zero when the call failed even if it
 *                                  returned a "not found" value
 *   CSONPATH_CLEAR_EXCEPTION()     clear a stale error before a new sequence
 *                                  of calls (e.g. Rust thread-local capture)
 */
#ifndef CSONPATH_EXTRA_ROOT_H_
#define CSONPATH_EXTRA_ROOT_H_

#ifndef CSONPATH_FUNC
# error "csonpath_extra_root.h must be included after a csonpath backend header"
#endif

/*
 * Backends with an exception mechanism override this to signal that the
 * csonpath call failed even when it returned a "not found" value.
 */
#ifndef CSONPATH_EXCEPTION_OCCURRED
# define CSONPATH_EXCEPTION_OCCURRED() 0
#endif

/*
 * Backends with an exception mechanism override this to clear a stale error
 * before a new sequence of csonpath calls (e.g. Rust's thread-local capture).
 */
#ifndef CSONPATH_CLEAR_EXCEPTION
# define CSONPATH_CLEAR_EXCEPTION() ((void)0)
#endif

/*
 * Thin wrappers around the csonpath entry points that accept an extra_roots
 * array: csp_find_first, csp_find_all, csp_remove, csp_update_or_create,
 * csp_callback and csp_update_or_create_callback.
 *
 * Each wrapper binds `extra_roots` on the compiled path for the duration of
 * one call, then resets it to CSONPATH_NULL.  The underlying csonpath
 * function is called through CSONPATH_FUNC so prefixed backends keep working.
 *
 * Requirement for CSONPATH_EXTRA_ROOTS_WRAPPER: the first parameter of every
 * wrapped function must be named `p`, and its parameter list must contain the
 * `extra_roots` parameter.
 */
#define CSONPATH_EXTRA_ROOTS_WRAPPER(name, ret_type, params, call)	\
CSONPATH_STATINLINE ret_type name params				\
{									\
	ret_type ret;							\
									\
	p->extra_roots = extra_roots;					\
	ret = call;							\
	p->extra_roots = CSONPATH_NULL;					\
	return ret;							\
}

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_find_first, CSONPATH_JSON,
	(struct csonpath p[static 1], CSONPATH_JSON in, CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_find_first)(p, in))

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_find_all, CSONPATH_FIND_ALL_RET,
	(struct csonpath p[static 1], CSONPATH_JSON in, CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_find_all)(p, in))

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_remove, int,
	(struct csonpath p[static 1], CSONPATH_JSON in, CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_remove)(p, in))

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_update_or_create, int,
	(struct csonpath p[static 1], CSONPATH_JSON doc, CSONPATH_JSON value,
	 CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_update_or_create)(p, doc, value))

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_callback, int,
	(struct csonpath p[static 1], CSONPATH_JSON in,
	 CSONPATH_CALLBACK callback, CSONPATH_CALLBACK_DATA udata,
	 CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_callback)(p, in, callback, udata))

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_update_or_create_callback, int,
	(struct csonpath p[static 1], CSONPATH_JSON doc,
	 CSONPATH_CALLBACK callback, CSONPATH_CALLBACK_DATA udata,
	 CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_update_or_create_callback)(p, doc, callback, udata))

#endif /* CSONPATH_EXTRA_ROOT_H_ */
