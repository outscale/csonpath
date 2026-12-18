/*
 * BetterBee — EXPERIMENTAL JSON rule engine.
 * API and rule syntax may change without notice.
 *
 * BetterBee applies an ordered list of JSON rules (a JSON array) to a JSON
 * document.
 *
 * Rules:
 *   Each rule is an array [name, args...]:
 *
 *   ["cp", src, dst]        copy the first match (src may be a list of paths)
 *   ["force-cp", src, dst, fallback?]
 *                           same, or write fallback (default JSON null) when
 *                           no source yields a non-null value
 *   ["set", path, value]    update_or_create value (alias "change-val")
 *   ["mk-array", path]      create an empty array
 *   ["mk-object", path]     create an empty object
 *   ["rm", path]            remove matches (in-place output only)
 *   ["foreach-ref", path, body, count_path?]
 *                           run body for each match: $1 = index (offset by
 *                           count_path array length), $2 = element
 *   ["bb_script", path, rules]
 *                           walk path in write mode and run a sub-program per
 *                           match: $1 = current value (null if missing),
 *                           $2 = key/index, $3... = extra roots; write via $[$2]
 *   ["if-type", path, type, then, else?]
 *                           type: array|object|string|integer|boolean|null
 *   ["if-empty", path, then, else?]
 *   ["fail", message]       abort the run with message
 *
 * Compile-time shortcuts (expanded into bb_script sub-programs generated
 * from bb-extra.json into bb-extra.h by gen_all.sh):
 *
 *   ["listify", path]       wrap a non-array value in a one-element array;
 *                           arrays are left unchanged
 *   ["unlistify", path]     replace an array by its first element; fails on
 *                           an empty array; non-arrays are left unchanged
 *
 * Rules with an unknown name are passed to bb->unknow_callback (ignored when
 * it is NULL).
 *
 * Public API:
 *   better_bee_new(rules)   allocate and compile (NULL on allocation failure;
 *                           compile errors are kept in the object)
 *   bb_compile(&bb, rules)  (re)compile in place, returns 0 on success
 *   bb_run(&bb, in, out, extra_roots)
 *                           run rules; out == NULL writes into in
 *   bb_destroy(&bb)         release resources
 *   bb_error(&bb)           last error message (never NULL)
 *   BB_AUTO_DEINIT          cleanup attribute for a stack struct better_bee
 *   BB_AUTO_FREE            cleanup attribute for a heap struct better_bee *
 *   bb->unknow_callback     optional callback for unknown rules
 *
 * Include after a csonpath backend header:
 *   #include "csonpath_json-c.h"
 *   #include "better_bee.h"
 */
#include <strings.h>

#include "csonpath_extra_root.h"

/* Backends whose GET_STR does not return NULL for a non-string must opt
 * in with CSONPATH_NONSTRICT_STR: json-c stringifies it, and Python's
 * PyUnicode_AsUTF8 raises.  Strict backends (yyjson, Rust) pay nothing. */
#if defined(CSONPATH_NONSTRICT_STR)
#  define BB_GET_STR_STRICT(o) \
	(CSONPATH_IS_STR(o) ? CSONPATH_GET_STR(o) : NULL)
#else
#  define BB_GET_STR_STRICT(o) CSONPATH_GET_STR(o)
#endif

enum {
	BB_BROKEN,
	BB_CP,
	BB_FOREACH_REF,
	BB_IF_TYPE,
	BB_IF_EMPTY,
	BB_END,
	BB_UNKNOW,
	BB_MK_ARRAY,
	BB_MK_OBJECT,
	BB_RM,
	BB_SET,
	BB_SCRIPT,
#define BB_EXTRA_TOK(name, _) BB_##name,
#include "bb-extra.h"
	BB_FAIL
};

enum bb_type {
	BB_TYPE_ARRAY,
	BB_TYPE_OBJECT,
	BB_TYPE_STRING,
	BB_TYPE_INTEGER,
	BB_TYPE_BOOLEAN,
	BB_TYPE_NULL,
};

enum {
	BB_FLAG_MULT_SRCS = (1 << 0),
	/* force-cp: when no source yields a non-null value, write fallback
	 * to the destination instead of skipping it. */
	BB_FLAG_FORCE = (1 << 1),
};

struct bb_cpinfo {
	union {
		struct csonpath *src;
		struct csonpath **srcs;
	};
	struct csonpath *dst;
	int nb_srcs;
	CSONPATH_JSON fallback;	/* owned, BB_FLAG_FORCE only */
};

struct better_bee;

struct bb_inst {
	int16_t f;
	int16_t t;		/* logical type: compiler, destroy, tests */
	void *tp;		/* handler label (enum -> label), set by bb_add_inst */
	union {
		struct bb_cpinfo cp;
		struct {
			struct csonpath *src;	/* compiled with CSONPATH_RETURN_EMPTY_ARRAY */
			struct csonpath *path_to_count;	/* path_to_count, or NULL */
			int next_inst;
		} foreach;
		struct {
			struct csonpath *path;
			int type;	/* BB_IF_TYPE only, unused by BB_IF_EMPTY */
			int next_inst;	/* first instruction of the else block */
			int end_inst;	/* first instruction after the whole if */
		} if_type;
		struct csonpath *path;	/* BB_MK_ARRAY / BB_MK_OBJECT / BB_RM */
		struct {
			CSONPATH_JSON value;	/* owned constant from the rule */
			struct csonpath *dst;
		} set;
		struct {
			struct csonpath *path;
			struct better_bee *sub;
		} csonpath_bb;
		CSONPATH_JSON json;
	};
};

enum bb_err {
	BB_EOK = 0,
	BB_ENOMEM,	/* allocation failed */
	BB_ERULES,	/* malformed rule set */
	BB_EPATH,	/* csonpath refused a path at compile time */
	BB_ERUN,	/* csonpath failed while running */
	BB_ECALLBACK,	/* the unknown-rule callback failed */
	BB_EFAIL,	/* a `fail` instruction was executed */
};

struct better_bee {
	struct bb_inst *ilst;
	size_t ilst_l;
	size_t ilst_s;
	void *udata;
	int (*unknow_callback)(struct better_bee *, CSONPATH_JSON rules_line, CSONPATH_JSON in,
			       CSONPATH_JSON out, CSONPATH_JSON extra_roots);
	enum bb_err err;
	char *errmsg;	/* owned, NULL when err is BB_ENOMEM/BB_EOK */
	/* enum -> handler label, bound once by bb_compile (labels are
	 * function-scoped, so the table cannot be built at file scope). */
	void *labels[BB_FAIL + 1];
	int relocated;	/* 1 once the label table is bound */
};

static void bb_destroy(struct better_bee bb[static 1]);
static int bb_compile(struct better_bee bb[static 1], CSONPATH_JSON in);
static int bb_run_(struct better_bee bb[static 1], struct bb_inst ist[static 1],
		   CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots);

#define BB_AUTO_DEINIT __attribute__((cleanup(bb_destroy)))

/*
 * Allocate a BetterBee and compile `rules` into it.
 * Returns NULL on allocation failure.  On a rule error the object is still
 * returned with err/errmsg set, so the caller can report it through
 * bb_error() or bb_propagate_error().
 */
static inline struct better_bee *better_bee_new(CSONPATH_JSON rules)
{
	struct better_bee *bb = malloc(sizeof *bb);

	if (!bb)
		return NULL;
	*bb = (struct better_bee){0};
	bb_compile(bb, rules);
	return bb;
}

/* Heap counterpart: bb_destroy() + free().  Used where a struct better_bee
 * is stored behind a pointer (nested csonpath_bb programs, callers). */
static inline void bb_auto_free(struct better_bee **bb)
{
	if (!*bb)
		return;
	bb_destroy(*bb);
	free(*bb);
	*bb = NULL;
}

#define BB_AUTO_FREE __attribute__((cleanup(bb_auto_free)))

CSONPATH_STATINLINE int csp_csonpath_bb(struct csonpath p[static 1],
					CSONPATH_JSON doc,
					struct better_bee *bb,
					CSONPATH_JSON extra_roots);

static inline void bb_destroy_inst(struct bb_inst ist[static 1])
{
	switch (ist->t) {
	case BB_FOREACH_REF:
		csonpath_destroy(ist->foreach.src);
		csonpath_destroy(ist->foreach.path_to_count);
		break;

	case BB_IF_TYPE:
	case BB_IF_EMPTY:
		csonpath_destroy(ist->if_type.path);
		break;
	case BB_CP:
		if (ist->f & BB_FLAG_MULT_SRCS) {
			for (int i = 0; i < ist->cp.nb_srcs; ++i) {
				csonpath_destroy(ist->cp.srcs[i]);
			}
			free(ist->cp.srcs);
		} else {
			csonpath_destroy(ist->cp.src);
		}
		csonpath_destroy(ist->cp.dst);
		if (ist->f & BB_FLAG_FORCE)
			CSONPATH_REMOVE(ist->cp.fallback);
		break;

	case BB_MK_ARRAY:
	case BB_MK_OBJECT:
	case BB_RM:
		csonpath_destroy(ist->path);
		break;

	case BB_SET:
		csonpath_destroy(ist->set.dst);
		CSONPATH_REMOVE(ist->set.value);
		break;

	case BB_SCRIPT:
		csonpath_destroy(ist->csonpath_bb.path);
		bb_auto_free(&ist->csonpath_bb.sub);
		break;

	case BB_UNKNOW:
	case BB_FAIL:
		CSONPATH_REMOVE(ist->json);
		break;

	case BB_BROKEN:
		break;
	}	
}

static int bb_add_inst(struct better_bee bb[static 1], struct bb_inst inst)
{
	if (bb->ilst_l >= bb->ilst_s) {
		size_t new_cap = bb->ilst_s ? bb->ilst_s * 2 : 8;

		struct bb_inst *tmp = realloc(bb->ilst, new_cap * sizeof(*bb->ilst));
		if (!tmp)
			return -1;

		bb->ilst = tmp;
		bb->ilst_s = new_cap;
	}

	inst.tp = bb->labels[inst.t];
	bb->ilst[bb->ilst_l++] = inst;
	return 0;
}

static inline const char *bb_error(const struct better_bee bb[static 1])
{
	if (bb->errmsg)
		return bb->errmsg;
	return bb->err == BB_ENOMEM ? "out of memory" : "";
}

static void bb_fail(struct better_bee bb[static 1], enum bb_err err, const char *msg)
{
	char *copy = NULL;

	if (bb->err != BB_EOK)	/* first error wins */
		return;
	if (msg) {
		copy = strdup(msg);
		if (!copy)
			err = BB_ENOMEM;
	}
	bb->err = err;
	bb->errmsg = copy;
}

static void bb_clear_error(struct better_bee bb[static 1])
{
	free(bb->errmsg);
	bb->errmsg = NULL;
	bb->err = BB_EOK;
}

/*
 * Copy the error of a nested sub-program into its parent.  ENOMEM never
 * carries a message; any other error keeps the original message, falling
 * back to `fallback` when the sub-program did not provide one.
 */
static void bb_propagate_error(struct better_bee dst[static 1],
			       const struct better_bee src[static 1],
			       const char *fallback)
{
	enum bb_err err = src->err ? src->err : BB_ERUN;
	const char *msg = src->errmsg;

	if (err != BB_ENOMEM && !msg)
		msg = fallback;
	bb_fail(dst, err, msg);
}

static void bb_fail_rule(struct better_bee bb[static 1], intptr_t idx, const char *what)
{
	char tmp[160];

	snprintf(tmp, sizeof tmp, "rule %ld: %s", (long)idx, what);
	bb_fail(bb, BB_ERULES, tmp);
}

/*
 * csonpath_new() swallows the real compile error to stderr and returns
 * NULL.  Compile with csonpath_new_ex(path, CSONPATH_NO_DETROY) instead so
 * compile_error can be copied into the better_bee.  On failure `dst` is
 * left NULL and the caller decides how to unwind.
 */
#define BB_COMPILE_PATH(bb, dst, path)					\
	do {								\
		CSONPATH_CLEANUP_STR const char *bb_path_ = (path);	\
									\
		(dst) = NULL;						\
		if (!bb_path_) {					\
			bb_fail(bb, BB_ERULES, "path must be a string"); \
			break;						\
		}							\
		(dst) = CSONPATH_FUNC(csonpath_new_ex)(			\
			bb_path_, CSONPATH_NO_DETROY);			\
		if (!(dst)) {						\
			bb_fail(bb, BB_ENOMEM, NULL);			\
			break;						\
		}							\
		if ((dst)->compile_error) {				\
			bb_fail(bb, BB_EPATH, (dst)->compile_error);	\
			CSONPATH_FUNC(csonpath_destroy)(dst);		\
			(dst) = NULL;					\
		}							\
	} while (0)

/* if-type accepts the same type names as the csonpath @type() selectors,
 * plus object/array/boolean.  "integer" follows CSONPATH_IS_NUM.
 * names[] follows enum bb_type order. */
static int bb_parse_type(CSONPATH_JSON value)
{
	static const char *const names[] = {
		"array", "object", "string", "integer", "boolean", "null"
	};
	CSONPATH_CLEANUP_STR const char *s = BB_GET_STR_STRICT(value);

	if (!s)
		return -1;
	for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
		if (!strcasecmp(s, names[i]))
			return i;
	return -1;
}

static _Bool bb_type_matches(int type, CSONPATH_JSON value)
{
	switch (type) {
	case BB_TYPE_ARRAY:
		return CSONPATH_IS_ARRAY(value);
	case BB_TYPE_OBJECT:
		return CSONPATH_IS_OBJ(value);
	case BB_TYPE_STRING:
		return CSONPATH_IS_STR(value);
	case BB_TYPE_INTEGER:
		return CSONPATH_IS_NUM(value);
	case BB_TYPE_BOOLEAN:
		return CSONPATH_IS_BOOL(value);
	case BB_TYPE_NULL:
		return CSONPATH_IS_NULL(value);
	}
	return 0;
}

static int bb_compile_block(struct better_bee bb[static 1], CSONPATH_JSON in)
{
	CSONPATH_JSON line;
	/* frees the cp dst if the instruction never reaches ilst */
	struct csonpath *to_destroy = NULL;

	if (!CSONPATH_IS_ARRAY(in)) {
		bb_fail(bb, BB_ERULES, "rules must be an array");
		goto broken;
	}

	CSONPATH_FOREACH_ARRAY(in, line, idx) {
		CSONPATH_CLEANUP_STR const char *s = NULL;

		if (!CSONPATH_IS_ARRAY(line)) {
			bb_fail_rule(bb, idx, "expected an array");
			goto broken;
		}
		s = BB_GET_STR_STRICT(CSONPATH_AT(line, 0));
		if (!s) {
			bb_fail_rule(bb, idx, "name must be a string");
			goto broken;
		}
		if (!strcmp(s, "cp") || !strcmp(s, "force-cp")) {
			struct bb_inst icp = {.t=BB_CP};
			CSONPATH_JSON src = CSONPATH_AT(line, 1);
			struct csonpath *dst;
			int force = !strcmp(s, "force-cp");

			BB_COMPILE_PATH(bb, dst,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 2)));
			to_destroy = dst;
			if (!dst)
				goto broken;
			if (CSONPATH_IS_ARRAY(src)) {
				int l = (int)CSONPATH_ARRAY_LENGTH(src);
				struct csonpath **srcs;

				if (!l) {
					bb_fail_rule(bb, idx, "cp source list is empty");
					goto broken;
				}
				srcs = malloc(l * sizeof *srcs);
				if (!srcs) {
					bb_fail(bb, BB_ENOMEM, NULL);
					goto broken;
				}
				icp.f |= BB_FLAG_MULT_SRCS;
				for (int i = 0; i < l; ++i) {
					BB_COMPILE_PATH(bb, srcs[i],
							BB_GET_STR_STRICT(CSONPATH_AT(src, i)));
					if (!srcs[i]) {
						for (--i; i >= 0; --i)
							CSONPATH_FUNC(csonpath_destroy)(srcs[i]);
						free(srcs);
						goto broken;
					}
				}
				icp.cp.nb_srcs = l;
				icp.cp.srcs = srcs;
			} else {
				BB_COMPILE_PATH(bb, icp.cp.src,
						BB_GET_STR_STRICT(src));
				if (!icp.cp.src)
					goto broken;
			}
			icp.cp.dst = dst;
			if (force) {
				/* force-cp writes `fallback` when every source is
				 * missing or null; default is a JSON null. */
				icp.f |= BB_FLAG_FORCE;
				if (CSONPATH_ARRAY_LENGTH(line) > 3)
					icp.cp.fallback = CSONPATH_INREF(
						CSONPATH_AT(line, 3));
				else
					icp.cp.fallback = CSONPATH_NEW_NULL();
			}
			if (bb_add_inst(bb, icp) < 0) {
				if (icp.f & BB_FLAG_MULT_SRCS) {
					for (int i = 0; i < icp.cp.nb_srcs; ++i)
						CSONPATH_FUNC(csonpath_destroy)(icp.cp.srcs[i]);
					free(icp.cp.srcs);
				} else {
					CSONPATH_FUNC(csonpath_destroy)(icp.cp.src);
				}
				if (icp.f & BB_FLAG_FORCE)
					CSONPATH_REMOVE(icp.cp.fallback);
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "foreach-ref")) {
			size_t self = bb->ilst_l;	/* AVANT l'add */
			struct bb_inst ifr = {.t = BB_FOREACH_REF};
			CSONPATH_JSON ptc = CSONPATH_AT(line, 3);

			BB_COMPILE_PATH(bb, ifr.foreach.src,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			if (!ifr.foreach.src)
				goto broken;
			if (ptc != CSONPATH_NULL) {
				BB_COMPILE_PATH(bb, ifr.foreach.path_to_count,
						BB_GET_STR_STRICT(ptc));
				if (!ifr.foreach.path_to_count) {
					CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.src);
					goto broken;
				}
			}
			if (bb_add_inst(bb, ifr) < 0) {
				if (ptc != CSONPATH_NULL)
					CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.path_to_count);
				CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.src);
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;
			}
			if (bb_compile_block(bb, CSONPATH_AT(line, 2)) < 0)
				goto broken;	/* the instruction is in ilst */
			/* re-fetch: the body may have reallocated ilst */
			bb->ilst[self].foreach.next_inst = (int)bb->ilst_l;
		} else if (!strcmp(s, "mk-array") || !strcmp(s, "mk-object")) {
			struct bb_inst imk = {
				.t = !strcmp(s, "mk-array") ? BB_MK_ARRAY
							    : BB_MK_OBJECT
			};

			BB_COMPILE_PATH(bb, imk.path,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = imk.path;
			if (!imk.path)
				goto broken;
			if (bb_add_inst(bb, imk) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns path */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "set") || !strcmp(s, "change-val")) {
			struct bb_inst iset = {.t = BB_SET};

			if (CSONPATH_ARRAY_LENGTH(line) < 3) {
				bb_fail_rule(bb, idx, "set needs a value");
				goto broken;
			}
			BB_COMPILE_PATH(bb, iset.set.dst,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = iset.set.dst;
			if (!iset.set.dst)
				goto broken;
			/* Owned constant: the rule tree does not have to outlive
			 * the program, and update_or_create() only borrows it. */
			iset.set.value = CSONPATH_INREF(CSONPATH_AT(line, 2));
			if (bb_add_inst(bb, iset) < 0) {
				CSONPATH_REMOVE(iset.set.value);
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "rm")) {
			struct bb_inst irm = {.t = BB_RM};

			BB_COMPILE_PATH(bb, irm.path,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = irm.path;
			if (!irm.path)
				goto broken;
			if (bb_add_inst(bb, irm) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns path */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "bb_script")) {
			struct bb_inst icb = {.t = BB_SCRIPT};
			BB_AUTO_FREE struct better_bee *sub = NULL;

			BB_COMPILE_PATH(bb, icb.csonpath_bb.path,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = icb.csonpath_bb.path;
			if (!icb.csonpath_bb.path)
				goto broken;
			sub = better_bee_new(CSONPATH_AT(line, 2));
			if (!sub) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy owns path */
			}
			if (sub->err != BB_EOK) {
				bb_propagate_error(bb, sub,
						   "bb_script: invalid sub-program");
				goto broken;	/* to_destroy owns path */
			}
			icb.csonpath_bb.sub = sub;
			if (bb_add_inst(bb, icb) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy owns path */
			}
			sub = NULL;	/* ownership transferred to ilst */
			to_destroy = NULL;
		} else if (!strcmp(s, "if-type")) {
			struct bb_inst iif = {.t = BB_IF_TYPE};
			CSONPATH_JSON els = CSONPATH_AT(line, 4);
			size_t self = bb->ilst_l;

			BB_COMPILE_PATH(bb, iif.if_type.path,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = iif.if_type.path;
			if (!iif.if_type.path) goto broken;
			iif.if_type.type = bb_parse_type(CSONPATH_AT(line, 2));
			if (iif.if_type.type < 0) {
				bb_fail_rule(bb, idx, "if-type: invalid type");
				goto broken;
			}
			if (bb_add_inst(bb, iif) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;
			}
			to_destroy = NULL;
			if (bb_compile_block(bb, CSONPATH_AT(line, 3)) < 0) goto broken;
			iif.if_type.next_inst = (int)bb->ilst_l;
			if (els != CSONPATH_NULL && bb_compile_block(bb, els) < 0)
				goto broken;
			iif.if_type.end_inst = (int)bb->ilst_l;
			iif.tp = bb->labels[iif.t];
			bb->ilst[self] = iif;
		} else if (!strcmp(s, "if-empty")) {
			struct bb_inst iif = {.t = BB_IF_EMPTY};
			CSONPATH_JSON els = CSONPATH_AT(line, 3);
			size_t self = bb->ilst_l;

			BB_COMPILE_PATH(bb, iif.if_type.path,
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1)));
			to_destroy = iif.if_type.path;
			if (!iif.if_type.path) goto broken;
			if (bb_add_inst(bb, iif) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;
			}
			to_destroy = NULL;
			if (bb_compile_block(bb, CSONPATH_AT(line, 2)) < 0) goto broken;
			iif.if_type.next_inst = (int)bb->ilst_l;
			if (els != CSONPATH_NULL && bb_compile_block(bb, els) < 0)
				goto broken;
			iif.if_type.end_inst = (int)bb->ilst_l;
			iif.tp = bb->labels[iif.t];
			bb->ilst[self] = iif;
		} else if (!strcmp(s, "fail")) {
			struct bb_inst ifail = {.t = BB_FAIL};
			CSONPATH_JSON msg = CSONPATH_AT(line, 1);

			if (!BB_GET_STR_STRICT(msg)) {
				bb_fail_rule(bb, idx,
					     "fail: message must be a string");
				goto broken;
			}
			ifail.json = CSONPATH_INREF(msg);
			if (bb_add_inst(bb, ifail) < 0) {
				CSONPATH_REMOVE(ifail.json);
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;
			}
		}
#define BB_EXTRA_TOK(name, rule_code)					\
		else if (!strcmp(s, #name)) {				\
			struct bb_inst icb = {.t = BB_SCRIPT};		\
			BB_AUTO_FREE struct better_bee *sub = NULL;	\
									\
			BB_COMPILE_PATH(bb, icb.csonpath_bb.path,	\
					BB_GET_STR_STRICT(CSONPATH_AT(line, 1))); \
			to_destroy = icb.csonpath_bb.path;		\
			if (!icb.csonpath_bb.path)			\
				goto broken;				\
			CSONPATH_JSON rule_json = CSONPATH_NULL;	\
			rule_code;					\
			sub = better_bee_new(rule_json);		\
			CSONPATH_REMOVE(rule_json);			\
			if (!sub) {					\
				bb_fail(bb, BB_ENOMEM, NULL);		\
				goto broken;	/* to_destroy owns path */ \
			}						\
			if (sub->err != BB_EOK) {			\
				bb_propagate_error(bb, sub,		\
						   "bb_script: invalid sub-program"); \
				goto broken;	/* to_destroy owns path */ \
			}						\
			icb.csonpath_bb.sub = sub;			\
			if (bb_add_inst(bb, icb) < 0) {			\
				bb_fail(bb, BB_ENOMEM, NULL);		\
				goto broken;	/* to_destroy owns path */ \
			}						\
			sub = NULL;	/* ownership transferred to ilst */ \
			to_destroy = NULL;				\
		}
#include "bb-extra.h"
		else {
			/* CSONPATH_INREF must hand back an owned handle: backends
			 * with refcounts return the same object incremented, the
			 * Rust backend (no refcount) returns a clone. */
			CSONPATH_JSON owned = CSONPATH_INREF(line);

			if (bb_add_inst(bb, (struct bb_inst){
						.t = BB_UNKNOW,
						.json = owned}) < 0) {
				CSONPATH_REMOVE(owned);
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;
			}
		}
	}
	if (bb_add_inst(bb, (struct bb_inst){.t = BB_END}) < 0) {
		bb_fail(bb, BB_ENOMEM, NULL);
		return -1;
	}
	return 0;

broken:
	if (bb->err == BB_EOK)
		bb_fail(bb, BB_ERULES, "invalid rules");
	CSONPATH_FUNC(csonpath_destroy)(to_destroy);
	return -1;
}

static int bb_compile(struct better_bee bb[static 1], CSONPATH_JSON in)
{
	struct bb_inst bind = {.t = BB_END};

	bb_destroy(bb);
	/* Bind the handler table first: the labels live inside bb_run_, so
	 * that is the only place their addresses can be taken.  On this
	 * first call bb_run_ only fills bb->labels and returns; every
	 * instruction then gets its ->tp in bb_add_inst. */
	if (bb_run_(bb, &bind, NULL, NULL, NULL) < 0)
		return -1;
	if (bb_compile_block(bb, in) < 0) {
		/*
		 * A half-built program is not safe to walk: the first
		 * instruction becomes the BB_BROKEN sentinel (its resources
		 * are released here).  bb->ilst_l and the following
		 * instructions stay intact; bb_destroy will release them all.
		 * bb->errmsg (the real compile error) must survive until
		 * pybb_raise.
		 */
		if (bb->ilst_l) {
			bb_destroy_inst(&bb->ilst[0]);
			bb->ilst[0] = (struct bb_inst){
				.t = BB_BROKEN,
				.tp = bb->labels[BB_BROKEN]
			};
		} else if (bb_add_inst(bb, (struct bb_inst){.t = BB_BROKEN}) < 0) {
			bb_fail(bb, BB_ENOMEM, NULL);
		}
		return -1;
	}
	return 0;
}

static int bb_run_(struct better_bee bb[static 1], struct bb_inst ist[static 1], CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (ist->t == BB_BROKEN) {
		return -1;
	}

	/*
	 * bb_compile calls us once, with a detached BB_END, to bind the
	 * handler table: the labels are function-scoped, so this is the
	 * only place their addresses can be taken.  Nothing runs on that
	 * call; the per-instruction ->tp is then filled by bb_add_inst.
	 */
	if (!bb->relocated) {
		bb->labels[BB_BROKEN] = &&l_broken;
		bb->labels[BB_CP] = &&l_cp;
		bb->labels[BB_FOREACH_REF] = &&l_foreach;
		bb->labels[BB_IF_TYPE] = &&l_if_type;
		bb->labels[BB_IF_EMPTY] = &&l_if_empty;
		bb->labels[BB_END] = &&l_end;
		bb->labels[BB_UNKNOW] = &&l_unknow;
		bb->labels[BB_MK_ARRAY] = &&l_mk_array;
		bb->labels[BB_MK_OBJECT] = &&l_mk_object;
		bb->labels[BB_RM] = &&l_rm;
		bb->labels[BB_SET] = &&l_set;
		bb->labels[BB_SCRIPT] = &&l_script;
		bb->labels[BB_FAIL] = &&l_fail;

		bb->relocated = 1;
		return 0;
	}
	goto *ist->tp;

l_broken:
	return -1;

l_cp:
		{
			int mult_pos = 0;
			int found = 0;
			struct csonpath *cp_src;
			CSONPATH_JSON r;

		cp_again:
			if (ist->f & BB_FLAG_MULT_SRCS) {
				if (mult_pos >= ist->cp.nb_srcs)
					goto cp_fallback;
				cp_src = ist->cp.srcs[mult_pos++];
			} else {
				cp_src = ist->cp.src;
			}
				
			r = csp_find_first(cp_src, in, extra_roots);
			if (CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "path evaluation failed");
				return -1;
			}
			if (!CSONPATH_IS_NULL(r)) {
				found = 1;
				if (csp_update_or_create(ist->cp.dst, out, r,
							 extra_roots) < 0 ||
				    CSONPATH_EXCEPTION_OCCURRED()) {
					bb_fail(bb, BB_ERUN, "copy failed");
					return -1;
				}
			} else if (ist->f & BB_FLAG_MULT_SRCS) {
				goto cp_again;
			}
		cp_fallback:
			if (!found && (ist->f & BB_FLAG_FORCE)) {
				if (csp_update_or_create(ist->cp.dst, out,
							 ist->cp.fallback,
							 extra_roots) < 0 ||
				    CSONPATH_EXCEPTION_OCCURRED()) {
					bb_fail(bb, BB_ERUN, "force-cp failed");
					return -1;
				}
			}
			++ist;
			goto *ist->tp;
		}

l_foreach:
		{
			CSONPATH_AUTO CSONPATH_JSON elems = NULL;
			size_t start = 0, l, i;

			elems = csp_find_all(ist->foreach.src, in, extra_roots);
			if (CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "path evaluation failed");
				return -1;
			}
			if (ist->foreach.path_to_count) {
				/* borrowed: never wrap in CSONPATH_AUTO */
				CSONPATH_JSON to_cnt =
					csp_find_first(ist->foreach.path_to_count,
						       out, extra_roots);
				if (CSONPATH_EXCEPTION_OCCURRED()) {
					bb_fail(bb, BB_ERUN,
						"path evaluation failed");
					return -1;
				}
				if (!CSONPATH_IS_NULL(to_cnt) &&
				    CSONPATH_IS_ARRAY(to_cnt))
					start = CSONPATH_ARRAY_LENGTH(to_cnt);
			}

			if (!CSONPATH_IS_NULL(elems)) {
				CSONPATH_AUTO CSONPATH_JSON roots = NULL;

				roots = CSONPATH_NEW_ARRAY();
				if (!roots) {
					bb_fail(bb, BB_ENOMEM, NULL);
					return -1;
				}
				l = CSONPATH_ARRAY_LENGTH(elems);
				for (i = 0; i < l; ++i) {
					CSONPATH_JSON el = CSONPATH_AT(elems, i);
					CSONPATH_AUTO CSONPATH_JSON idx = NULL;

					CSONPATH_ARRAY_CLEAR(roots);
					idx = CSONPATH_NEW_INT(i + start);
					if (!idx) {
						bb_fail(bb, BB_ENOMEM, NULL);
						return -1;
					}
					CSONPATH_ARRAY_APPEND(roots, idx);
					CSONPATH_ARRAY_APPEND(roots, el);
					if (CSONPATH_EXCEPTION_OCCURRED()) {
						bb_fail(bb, BB_ENOMEM, NULL);
						return -1;
					}

					/* stops on the body's BB_END */
					if (bb_run_(bb, ist + 1, in, out, roots) < 0)
						return -1;
				}
			}

			/* body finished, or empty: skip the block */
			ist = bb->ilst + ist->foreach.next_inst;
		}
		/* dispatch outside of `elems` scope: an indirect goto must
		 * not jump out of a cleanup variable's scope. */
		goto *ist->tp;

l_mk_array:
l_mk_object:
		{
			CSONPATH_AUTO CSONPATH_JSON empty =
				ist->t == BB_MK_ARRAY ? CSONPATH_NEW_ARRAY()
						      : CSONPATH_NEW_OBJECT();

			if (!empty) {
				bb_fail(bb, BB_ENOMEM, NULL);
				return -1;
			}
			if (csp_update_or_create(ist->path, out, empty,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN,
					ist->t == BB_MK_ARRAY ? "mk-array failed"
							      : "mk-object failed");
				return -1;
			}
			++ist;
		}
		/* dispatch outside of `empty` scope (see l_foreach) */
		goto *ist->tp;

l_rm:
		if (out != in) {
			/* CDJ's rm only supports in-place deletion. */
			bb_fail(bb, BB_ERUN,
				"rm: separate output is not supported");
			return -1;
		}
		if (csp_remove(ist->path, out, extra_roots) < 0 ||
		    CSONPATH_EXCEPTION_OCCURRED()) {
			bb_fail(bb, BB_ERUN, "rm failed");
			return -1;
		}
		++ist;
		goto *ist->tp;

l_set:
			if (csp_update_or_create(ist->set.dst, out, ist->set.value,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "set failed");
				return -1;
			}
			++ist;
			goto *ist->tp;

l_script:
		{
			struct better_bee *sub = ist->csonpath_bb.sub;

			sub->unknow_callback = bb->unknow_callback;
			sub->udata = bb->udata;
			if (csp_csonpath_bb(ist->csonpath_bb.path, out,
					    sub, extra_roots) < 0) {
				bb_propagate_error(bb, sub, "bb_script failed");
				return -1;
			}
			++ist;
			goto *ist->tp;
		}

l_if_type:
		{
			CSONPATH_JSON value = csp_find_first(ist->if_type.path,
							     in, extra_roots);

			if (CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "path evaluation failed");
				return -1;
			}
			if (bb_type_matches(ist->if_type.type, value)) {
				if (bb_run_(bb, ist + 1, in, out, extra_roots) < 0)
					return -1;
			} else if (ist->if_type.next_inst != ist->if_type.end_inst) {
				if (bb_run_(bb, bb->ilst + ist->if_type.next_inst,
					    in, out, extra_roots) < 0)
					return -1;
			}
			/* skips the then block (and the else block if present) */
			ist = bb->ilst + ist->if_type.end_inst;
			goto *ist->tp;
		}

l_unknow:
			if (bb->unknow_callback &&
			    bb->unknow_callback(bb, ist->json,
						in, out, extra_roots) < 0) {
				bb_fail(bb, BB_ECALLBACK, "callback failed");
				return -1;
			}
			++ist;
			goto *ist->tp;

l_if_empty:
		{
			CSONPATH_JSON value = csp_find_first(ist->if_type.path,
							     in, extra_roots);

			if (CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "path evaluation failed");
				return -1;
			}
			if (CSONPATH_IS_ARRAY(value) &&
			    CSONPATH_ARRAY_LENGTH(value) == 0) {
				if (bb_run_(bb, ist + 1, in, out, extra_roots) < 0)
					return -1;
			} else if (ist->if_type.next_inst != ist->if_type.end_inst) {
				if (bb_run_(bb, bb->ilst + ist->if_type.next_inst,
					    in, out, extra_roots) < 0)
					return -1;
			}
			/* skips the then block (and the else block if present) */
			ist = bb->ilst + ist->if_type.end_inst;
			goto *ist->tp;
		}

l_fail:
	bb_fail(bb, BB_EFAIL, BB_GET_STR_STRICT(ist->json));
	return -1;

l_end:
	return 0;
}

static int bb_run(struct better_bee bb[static 1], CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (CSONPATH_IS_NULL(out))
		out = in;
	if (!bb->ilst) {
		bb_fail(bb, BB_ENOMEM, NULL);
		return -1;
	}
	if (bb->ilst->t == BB_BROKEN)
		return -1;	/* keep the compile error */
	bb_clear_error(bb);
	CSONPATH_CLEAR_EXCEPTION();
	return bb_run_(bb, bb->ilst, in, out, extra_roots);
}

static void bb_destroy(struct better_bee bb[static 1])
{
	for (size_t i = 0; i < bb->ilst_l; ++i)
		bb_destroy_inst(&bb->ilst[i]);

	free(bb->ilst);
	free(bb->errmsg);
	*bb = (struct better_bee){};
}

/*
 * csonpath_bb: csonpath -> BetterBee.
 *
 * Same traversal as csonpath_update_or_create_callback, but the host
 * callback is replaced by the native execution of a BetterBee sub-program.
 * The current value and the slot are exposed to the sub-program through
 * extra roots:
 *   $1 = current value (null when the leaf does not exist)
 *   $2 = key/index of the slot in the parent
 *   $3... = enclosing extra roots (cjp->extra_roots)
 *
 * The sub-program writes the slot with $[$2], without a temporary document.
 */
static int bb_csonpath_bb_match(struct better_bee bb[static 1],
				CSONPATH_JSON parent,
				const struct csonpath_child_info ci[static 1],
				CSONPATH_JSON cur,
				CSONPATH_JSON extra_roots)
{
	CSONPATH_AUTO CSONPATH_JSON roots = NULL;
	CSONPATH_AUTO CSONPATH_JSON key = NULL;
	CSONPATH_AUTO CSONPATH_JSON missing = NULL;
	size_t i, l;

	if (CSONPATH_IS_NULL(parent) || ci->type == CSONPATH_NONE) {
		bb_fail(bb, BB_ERUN, "csonpath_bb: cannot write the root");
		return -1;
	}

	/* update_or_create_callback passes tmp == CSONPATH_NULL for a
	 * missing leaf: expose it to the sub-program as a null value so it
	 * can create the leaf through $[$2].  Some backends (json-c)
	 * represent null as a NULL pointer, so a NULL result is valid here. */
	if (cur == CSONPATH_NULL) {
		missing = CSONPATH_NEW_NULL();
		cur = missing;
	}

	roots = CSONPATH_NEW_ARRAY();
	if (!roots) {
		bb_fail(bb, BB_ENOMEM, NULL);
		return -1;
	}

	CSONPATH_ARRAY_APPEND(roots, cur);
	if (ci->type == CSONPATH_STR)
		key = CSONPATH_NEW_STR(ci->key);
	else
		key = CSONPATH_NEW_INT(ci->idx);
	if (!key) {
		bb_fail(bb, BB_ENOMEM, NULL);
		return -1;
	}
	CSONPATH_ARRAY_APPEND(roots, key);

	if (!CSONPATH_IS_NULL(extra_roots)) {
		l = CSONPATH_ARRAY_LENGTH(extra_roots);
		for (i = 0; i < l; ++i)
			CSONPATH_ARRAY_APPEND(roots, CSONPATH_AT(extra_roots, i));
	}
	if (CSONPATH_EXCEPTION_OCCURRED()) {
		bb_fail(bb, BB_ENOMEM, NULL);
		return -1;
	}

	return bb_run(bb, parent, parent, roots);
}

/*
 * csonpath_bb(cjp, doc, bb): third csonpath_do.h instantiation,
 * modelled on update_or_create_callback.
 *
 * - write traversal (creates missing intermediate containers);
 * - re-fetch the current element after each sub-program;
 * - extra roots read from cjp->extra_roots, set by csp_csonpath_bb().
 */
#undef CSONPATH_NONE_FOUND_RET
#define CSONPATH_NONE_FOUND_RET 0
#undef CSONPATH_GETTER_ERR
#define CSONPATH_GETTER_ERR(args...) do {	\
	CSONPATH_FORMAT_EXCEPTION(args);	\
	return -1;				\
    } while (0)

#define CSONPATH_DO_DECLARATION			\
	int nb_res = 0;

#define CSONPATH_DO_RET_TYPE int
#define CSONPATH_DO_FUNC_NAME bb
#define CSONPATH_DO_RETURN						\
    if (need_reloop && tmp == value) {					\
	*need_reloop = 1;						\
    }									\
    if (bb_csonpath_bb_match(bb, ctx, child_info, tmp,			\
			     (CSONPATH_JSON)cjp->extra_roots) < 0)	\
	return -1;							\
    return 1;

#define CSONPATH_DO_EXTRA_ARGS						\
	, struct better_bee *bb
#define CSONPATH_DO_EXTRA_ARGS_IN					\
	, bb, &(struct csonpath_child_info ){}, NULL
#define CSONPATH_DO_EXTRA_ARGS_NEESTED					\
	, bb,								\
	CSONPATH_FUNC(csonpath_child_info_set)(&(struct csonpath_child_info ){}, \
					       tmp, (intptr_t)key_idx),	\
	&need_reloop_in
#define CSONPATH_DO_EXTRA_ARGS_FIND_ALL					\
	, bb, child_info, need_reloop
#define CSONPATH_DO_EXTRA_DECLARATION					\
	CSONPATH_DO_EXTRA_ARGS, struct csonpath_child_info *child_info,	\
	int *need_reloop

#define CSONPATH_DO_FOREACH_PRE_SET					\
    const struct csonpath_child_info csonpath_cur_child_info =		\
	*CSONPATH_FUNC(csonpath_child_info_set)(child_info, tmp,		\
					       (intptr_t)key_idx);

#define CSONPATH_DO_FIND_ALL do {					\
	if (tret < 0) return tret;					\
	nb_res += tret;							\
	el = CSONPATH_FUNC(csonpath_child_info_refetch)			\
	    (tmp, &csonpath_cur_child_info);				\
    } while (0)
#define CSONPATH_DO_FILTER_FIND						\
    do { if (tret < 0) return tret; CSONPATH_GOTO_ON_RELOOP(filter_again); } while (0)
#define CSONPATH_DO_RANGE do {						\
	if (tret < 0) return tret;					\
	nb_res += tret;							\
	(void)csonpath_cur_child_info;					\
    } while (0)
#define CSONPATH_DO_GET_UNION_POST					\
    do { if (tret < 0) return tret; nb_res += tret; } while (0)

#define CSONPATH_DO_FIND_ALL_PRE_LOOP int need_reloop_in = 0;
#define CSONPATH_DO_FILTER_PRE_LOOP CSONPATH_PREPARE_RELOOP(filter_again)
#define CSONPATH_DO_FIND_ALL_OUT return nb_res;

#define CSONPATH_PRE_GET_ROOT						\
    if (csonpath_is_endish_inst(walker[1])) {				\
	bb_fail(bb, BB_ERUN, "csonpath_bb: cannot write the root");	\
	return -1;							\
    }

#define CSONPATH_PRE_GET_OBJ(this_idx)					\
    if (tmp != CSONPATH_NULL && !CSONPATH_IS_OBJ(tmp)) {		\
	CSONPATH_GETTER_ERR("Unable to follow path(%s): Dict expected", this_idx); \
    }									\
    CSONPATH_UPDATE_CHECK_EXIST(CSONPATH_NEW_OBJECT);			\
    CSONPATH_FUNC(csonpath_child_info_set)(child_info, tmp, (intptr_t)this_idx);

#define CSONPATH_PRE_GET(this_idx)					\
    if (tmp != CSONPATH_NULL && !CSONPATH_IS_ARRAY(tmp)) {		\
	CSONPATH_GETTER_ERR("Unable to follow path(%d): List expected", this_idx); \
    }									\
    CSONPATH_UPDATE_CHECK_EXIST(CSONPATH_NEW_ARRAY);			\
    CSONPATH_FUNC(csonpath_child_info_set)(child_info, tmp, this_idx);

#define CSONPATH_DO_GET_NOTFOUND(osef) goto next_inst;

#include "csonpath_do.h"

CSONPATH_EXTRA_ROOTS_WRAPPER(
	csp_csonpath_bb, int,
	(struct csonpath p[static 1], CSONPATH_JSON doc,
	 struct better_bee *bb, CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_bb)(p, doc, bb))
