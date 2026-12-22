/*
 * csonpathBetterDeal — EXPERIMENTAL JSON rule engine.
 * API and rule syntax may change without notice.
 *
 * csonpathBetterDeal applies an ordered list of JSON rules (a JSON array) to a JSON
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
 *                           run body for each match: $1/$index = index (offset
 *                           by count_path array length), $2/$item = element
 *   ["cbd_script", path, rules]
 *                           walk path in write mode and run a sub-program per
 *                           match: $1/$value = current value (null if missing),
 *                           $2/$key = key/index, $3... = extra roots; write via
 *                           $[$2] or $[$key]
 *   ["if-type", path, type, then, else?]
 *                           type: array|object|string|integer|boolean|null
 *   ["if-empty", path, then, else?]
 *   ["fail", message]       abort the run with message
 *
 * Compile-time shortcuts (expanded into cbd_script sub-programs generated
 * from cbd-extra.json into cbd-extra.h by gen_all.sh):
 *
 *   ["listify", path]       wrap a non-array value in a one-element array;
 *                           arrays are left unchanged
 *   ["unlistify", path]     replace an array by its first element; fails on
 *                           an empty array; non-arrays are left unchanged
 *
 * Rules with an unknown name are passed to cbd->unknow_callback (ignored when
 * it is NULL).
 *
 * Public API:
 *   cbd_new(rules)          allocate and compile (NULL on allocation failure;
 *                           compile errors are kept in the object)
 *   cbd_compile(&cbd, rules)  (re)compile in place, returns 0 on success
 *   cbd_run(&cbd, in, out, extra_roots)
 *                           run rules; out == NULL writes into in
 *   cbd_destroy(&cbd)         release resources
 *   cbd_error(&cbd)           last error message (never NULL)
 *   CBD_AUTO_DEINIT          cleanup attribute for a stack struct cbd
 *   CBD_AUTO_FREE            cleanup attribute for a heap struct cbd *
 *   cbd->unknow_callback     optional callback for unknown rules
 *
 * Include after a csonpath backend header:
 *   #include "csonpath_json-c.h"
 *   #include "csonpath_better_deal.h"
 */
#include <strings.h>

#include "csonpath_extra_root.h"

/* Backends whose GET_STR does not return NULL for a non-string must opt
 * in with CSONPATH_NONSTRICT_STR: json-c stringifies it, and Python's
 * PyUnicode_AsUTF8 raises.  Strict backends (yyjson, Rust) pay nothing. */
#if defined(CSONPATH_NONSTRICT_STR)
#  define CBD_GET_STR_STRICT(o) \
	(CSONPATH_IS_STR(o) ? CSONPATH_GET_STR(o) : NULL)
#else
#  define CBD_GET_STR_STRICT(o) CSONPATH_GET_STR(o)
#endif

enum {
	CBD_BROKEN,
	CBD_CP,
	CBD_FOREACH_REF,
	CBD_IF_TYPE,
	CBD_IF_EMPTY,
	CBD_END,
	CBD_UNKNOW,
	CBD_MK_ARRAY,
	CBD_MK_OBJECT,
	CBD_RM,
	CBD_SET,
	CBD_SCRIPT,
#define CBD_EXTRA_TOK(name, _) CBD_##name,
#include "cbd-extra.h"
	CBD_FAIL
};

enum cbd_type {
	CBD_TYPE_ARRAY,
	CBD_TYPE_OBJECT,
	CBD_TYPE_STRING,
	CBD_TYPE_INTEGER,
	CBD_TYPE_BOOLEAN,
	CBD_TYPE_NULL,
};

enum {
	CBD_FLAG_MULT_SRCS = (1 << 0),
	/* force-cp: when no source yields a non-null value, write fallback
	 * to the destination instead of skipping it. */
	CBD_FLAG_FORCE = (1 << 1),
};

struct cbd_cpinfo {
	union {
		struct csonpath *src;
		struct csonpath **srcs;
	};
	struct csonpath *dst;
	int nb_srcs;
	CSONPATH_JSON fallback;	/* owned, CBD_FLAG_FORCE only */
};

struct cbd;

struct cbd_inst {
	int16_t f;
	int16_t t;		/* logical type: compiler, destroy, tests */
	void *tp;		/* handler label (enum -> label), set by cbd_add_inst */
	union {
		struct cbd_cpinfo cp;
		struct {
			struct csonpath *src;	/* compiled with CSONPATH_RETURN_EMPTY_ARRAY */
			struct csonpath *path_to_count;	/* path_to_count, or NULL */
			int next_inst;
		} foreach;
		struct {
			struct csonpath *path;
			int type;	/* CBD_IF_TYPE only, unused by CBD_IF_EMPTY */
			int next_inst;	/* first instruction of the else block */
			int end_inst;	/* first instruction after the whole if */
		} if_type;
		struct csonpath *path;	/* CBD_MK_ARRAY / CBD_MK_OBJECT / CBD_RM */
		struct {
			CSONPATH_JSON value;	/* owned constant from the rule */
			struct csonpath *dst;
		} set;
		struct {
			struct csonpath *path;
			struct cbd *sub;
		} csonpath_cbd;
		CSONPATH_JSON json;
	};
};

enum cbd_err {
	CBD_EOK = 0,
	CBD_ENOMEM,	/* allocation failed */
	CBD_ERULES,	/* malformed rule set */
	CBD_EPATH,	/* csonpath refused a path at compile time */
	CBD_ERUN,	/* csonpath failed while running */
	CBD_ECALLBACK,	/* the unknown-rule callback failed */
	CBD_EFAIL,	/* a `fail` instruction was executed */
};

struct cbd {
	struct cbd_inst *ilst;
	size_t ilst_l;
	size_t ilst_s;
	void *udata;
	int (*unknow_callback)(struct cbd *, CSONPATH_JSON rules_line, CSONPATH_JSON in,
			       CSONPATH_JSON out, CSONPATH_JSON extra_roots);
	enum cbd_err err;
	char *errmsg;	/* owned, NULL when err is CBD_ENOMEM/CBD_EOK */
	/* enum -> handler label, bound once by cbd_compile (labels are
	 * function-scoped, so the table cannot be built at file scope). */
	void *labels[CBD_FAIL + 1];
	int relocated;	/* 1 once the label table is bound */
};

static void cbd_destroy(struct cbd cbd[static 1]);
static int cbd_compile_ex(struct cbd cbd[static 1], CSONPATH_JSON in,
			  CSONPATH_JSON aliases);
static int cbd_compile(struct cbd cbd[static 1], CSONPATH_JSON in);
static int cbd_run_(struct cbd cbd[static 1], struct cbd_inst ist[static 1],
		   CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots);

#define CBD_AUTO_DEINIT __attribute__((cleanup(cbd_destroy)))

/*
 * Allocate a csonpathBetterDeal and compile `rules` into it.
 * Returns NULL on allocation failure.  On a rule error the object is still
 * returned with err/errmsg set, so the caller can report it through
 * cbd_error() or cbd_propagate_error().
 */
static inline struct cbd *cbd_new_with_aliases(CSONPATH_JSON rules,
					       CSONPATH_JSON aliases)
{
	struct cbd *cbd = malloc(sizeof *cbd);

	if (!cbd)
		return NULL;
	*cbd = (struct cbd){0};
	cbd_compile_ex(cbd, rules, aliases);
	return cbd;
}

static inline struct cbd *cbd_new(CSONPATH_JSON rules)
{
	return cbd_new_with_aliases(rules, CSONPATH_NULL);
}

/* Heap counterpart: cbd_destroy() + free().  Used where a struct cbd
 * is stored behind a pointer (nested csonpath_cbd programs, callers). */
static inline void cbd_auto_free(struct cbd **cbd)
{
	if (!*cbd)
		return;
	cbd_destroy(*cbd);
	free(*cbd);
	*cbd = NULL;
}

#define CBD_AUTO_FREE __attribute__((cleanup(cbd_auto_free)))

CSONPATH_STATINLINE int csp_csonpath_cbd(struct csonpath p[static 1],
					CSONPATH_JSON doc,
					struct cbd *cbd,
					CSONPATH_JSON extra_roots);

static inline void cbd_destroy_inst(struct cbd_inst ist[static 1])
{
	switch (ist->t) {
	case CBD_FOREACH_REF:
		csonpath_destroy(ist->foreach.src);
		csonpath_destroy(ist->foreach.path_to_count);
		break;

	case CBD_IF_TYPE:
	case CBD_IF_EMPTY:
		csonpath_destroy(ist->if_type.path);
		break;
	case CBD_CP:
		if (ist->f & CBD_FLAG_MULT_SRCS) {
			for (int i = 0; i < ist->cp.nb_srcs; ++i) {
				csonpath_destroy(ist->cp.srcs[i]);
			}
			free(ist->cp.srcs);
		} else {
			csonpath_destroy(ist->cp.src);
		}
		csonpath_destroy(ist->cp.dst);
		if (ist->f & CBD_FLAG_FORCE)
			CSONPATH_REMOVE(ist->cp.fallback);
		break;

	case CBD_MK_ARRAY:
	case CBD_MK_OBJECT:
	case CBD_RM:
		csonpath_destroy(ist->path);
		break;

	case CBD_SET:
		csonpath_destroy(ist->set.dst);
		CSONPATH_REMOVE(ist->set.value);
		break;

	case CBD_SCRIPT:
		csonpath_destroy(ist->csonpath_cbd.path);
		cbd_auto_free(&ist->csonpath_cbd.sub);
		break;

	case CBD_UNKNOW:
	case CBD_FAIL:
		CSONPATH_REMOVE(ist->json);
		break;

	case CBD_BROKEN:
		break;
	}	
}

static int cbd_add_inst(struct cbd cbd[static 1], struct cbd_inst inst)
{
	if (cbd->ilst_l >= cbd->ilst_s) {
		size_t new_cap = cbd->ilst_s ? cbd->ilst_s * 2 : 8;

		struct cbd_inst *tmp = realloc(cbd->ilst, new_cap * sizeof(*cbd->ilst));
		if (!tmp)
			return -1;

		cbd->ilst = tmp;
		cbd->ilst_s = new_cap;
	}

	inst.tp = cbd->labels[inst.t];
	cbd->ilst[cbd->ilst_l++] = inst;
	return 0;
}

static inline const char *cbd_error(const struct cbd cbd[static 1])
{
	if (cbd->errmsg)
		return cbd->errmsg;
	return cbd->err == CBD_ENOMEM ? "out of memory" : "";
}

static void cbd_fail(struct cbd cbd[static 1], enum cbd_err err, const char *msg)
{
	char *copy = NULL;

	if (cbd->err != CBD_EOK)	/* first error wins */
		return;
	if (msg) {
		copy = strdup(msg);
		if (!copy)
			err = CBD_ENOMEM;
	}
	cbd->err = err;
	cbd->errmsg = copy;
}

static void cbd_clear_error(struct cbd cbd[static 1])
{
	free(cbd->errmsg);
	cbd->errmsg = NULL;
	cbd->err = CBD_EOK;
}

/*
 * Copy the error of a nested sub-program into its parent.  ENOMEM never
 * carries a message; any other error keeps the original message, falling
 * back to `fallback` when the sub-program did not provide one.
 */
static void cbd_propagate_error(struct cbd dst[static 1],
			       const struct cbd src[static 1],
			       const char *fallback)
{
	enum cbd_err err = src->err ? src->err : CBD_ERUN;
	const char *msg = src->errmsg;

	if (err != CBD_ENOMEM && !msg)
		msg = fallback;
	cbd_fail(dst, err, msg);
}

static void cbd_fail_rule(struct cbd cbd[static 1], intptr_t idx, const char *what)
{
	char tmp[160];

	snprintf(tmp, sizeof tmp, "rule %ld: %s", (long)idx, what);
	cbd_fail(cbd, CBD_ERULES, tmp);
}

/*
 * csonpath_new() swallows the real compile error to stderr and returns
 * NULL.  Compile with csonpath_new_ex(path, CSONPATH_NO_DETROY, CSONPATH_NULL) instead so
 * compile_error can be copied into the csonpath_better_deal.  On failure `dst` is
 * left NULL and the caller decides how to unwind.
 */
#define CBD_COMPILE_PATH(cbd, dst, path, aliases)			\
	do {								\
		CSONPATH_CLEANUP_STR const char *cbd_path_ = (path);	\
									\
		(dst) = NULL;						\
		if (!cbd_path_) {					\
			cbd_fail(cbd, CBD_ERULES, "path must be a string"); \
			break;						\
		}							\
		(dst) = CSONPATH_FUNC(csonpath_new_ex)(			\
			cbd_path_, CSONPATH_NO_DETROY, aliases);	\
		if (!(dst)) {						\
			cbd_fail(cbd, CBD_ENOMEM, NULL);			\
			break;						\
		}							\
		if ((dst)->compile_error) {				\
			cbd_fail(cbd, CBD_EPATH, (dst)->compile_error);	\
			CSONPATH_FUNC(csonpath_destroy)(dst);		\
			(dst) = NULL;					\
		}							\
	} while (0)

/* if-type accepts the same type names as the csonpath @type() selectors,
 * plus object/array/boolean.  "integer" follows CSONPATH_IS_NUM.
 * names[] follows enum cbd_type order. */
static int cbd_parse_type(CSONPATH_JSON value)
{
	static const char *const names[] = {
		"array", "object", "string", "integer", "boolean", "null"
	};
	CSONPATH_CLEANUP_STR const char *s = CBD_GET_STR_STRICT(value);

	if (!s)
		return -1;
	for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
		if (!strcasecmp(s, names[i]))
			return i;
	return -1;
}

static _Bool cbd_type_matches(int type, CSONPATH_JSON value)
{
	switch (type) {
	case CBD_TYPE_ARRAY:
		return CSONPATH_IS_ARRAY(value);
	case CBD_TYPE_OBJECT:
		return CSONPATH_IS_OBJ(value);
	case CBD_TYPE_STRING:
		return CSONPATH_IS_STR(value);
	case CBD_TYPE_INTEGER:
		return CSONPATH_IS_NUM(value);
	case CBD_TYPE_BOOLEAN:
		return CSONPATH_IS_BOOL(value);
	case CBD_TYPE_NULL:
		return CSONPATH_IS_NULL(value);
	}
	return 0;
}

struct cbd_alias_def {
	const char *name;
	int idx;
};

static CSONPATH_JSON cbd_make_aliases(const struct cbd_alias_def defs[static 1],
				      size_t n)
{
	CSONPATH_JSON aliases = CSONPATH_NEW_ARRAY();

	if (!aliases)
		return NULL;
	for (size_t i = 0; i < n; ++i) {
		CSONPATH_JSON pair = CSONPATH_NEW_ARRAY();
		CSONPATH_JSON el;

		if (!pair)
			goto fail;
		el = CSONPATH_NEW_STR(defs[i].name);
		if (!el) {
			CSONPATH_REMOVE(pair);
			goto fail;
		}
		CSONPATH_ARRAY_APPEND(pair, el);
		CSONPATH_REMOVE(el);
		el = CSONPATH_NEW_INT(defs[i].idx);
		if (!el) {
			CSONPATH_REMOVE(pair);
			goto fail;
		}
		CSONPATH_ARRAY_APPEND(pair, el);
		CSONPATH_REMOVE(el);
		CSONPATH_ARRAY_APPEND(aliases, pair);
		CSONPATH_REMOVE(pair);
		if (CSONPATH_EXCEPTION_OCCURRED())
			goto fail;
	}
	return aliases;
fail:
	CSONPATH_REMOVE(aliases);
	return NULL;
}

static const struct cbd_alias_def cbd_foreach_alias_defs[] = {
	{"index", 1},
	{"item", 2},
};

static const struct cbd_alias_def cbd_script_alias_defs[] = {
	{"value", 1},
	{"key", 2},
};

static int cbd_compile_block(struct cbd cbd[static 1], CSONPATH_JSON in,
			     CSONPATH_JSON aliases)
{
	CSONPATH_JSON line;
	/* frees the cp dst if the instruction never reaches ilst */
	struct csonpath *to_destroy = NULL;

	if (!CSONPATH_IS_ARRAY(in)) {
		cbd_fail(cbd, CBD_ERULES, "rules must be an array");
		goto broken;
	}

	CSONPATH_FOREACH_ARRAY(in, line, idx) {
		CSONPATH_CLEANUP_STR const char *s = NULL;

		if (!CSONPATH_IS_ARRAY(line)) {
			cbd_fail_rule(cbd, idx, "expected an array");
			goto broken;
		}
		s = CBD_GET_STR_STRICT(CSONPATH_AT(line, 0));
		if (!s) {
			cbd_fail_rule(cbd, idx, "name must be a string");
			goto broken;
		}
		if (!strcmp(s, "cp") || !strcmp(s, "force-cp")) {
			struct cbd_inst icp = {.t=CBD_CP};
			CSONPATH_JSON src = CSONPATH_AT(line, 1);
			struct csonpath *dst;
			int force = !strcmp(s, "force-cp");

			CBD_COMPILE_PATH(cbd, dst,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 2)),
					aliases);
			to_destroy = dst;
			if (!dst)
				goto broken;
			if (CSONPATH_IS_ARRAY(src)) {
				int l = (int)CSONPATH_ARRAY_LENGTH(src);
				struct csonpath **srcs;

				if (!l) {
					cbd_fail_rule(cbd, idx, "cp source list is empty");
					goto broken;
				}
				srcs = malloc(l * sizeof *srcs);
				if (!srcs) {
					cbd_fail(cbd, CBD_ENOMEM, NULL);
					goto broken;
				}
				icp.f |= CBD_FLAG_MULT_SRCS;
				for (int i = 0; i < l; ++i) {
					CBD_COMPILE_PATH(cbd, srcs[i],
							CBD_GET_STR_STRICT(CSONPATH_AT(src, i)),
							aliases);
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
				CBD_COMPILE_PATH(cbd, icp.cp.src,
						CBD_GET_STR_STRICT(src), aliases);
				if (!icp.cp.src)
					goto broken;
			}
			icp.cp.dst = dst;
			if (force) {
				/* force-cp writes `fallback` when every source is
				 * missing or null; default is a JSON null. */
				icp.f |= CBD_FLAG_FORCE;
				if (CSONPATH_ARRAY_LENGTH(line) > 3)
					icp.cp.fallback = CSONPATH_INREF(
						CSONPATH_AT(line, 3));
				else
					icp.cp.fallback = CSONPATH_NEW_NULL();
			}
			if (cbd_add_inst(cbd, icp) < 0) {
				if (icp.f & CBD_FLAG_MULT_SRCS) {
					for (int i = 0; i < icp.cp.nb_srcs; ++i)
						CSONPATH_FUNC(csonpath_destroy)(icp.cp.srcs[i]);
					free(icp.cp.srcs);
				} else {
					CSONPATH_FUNC(csonpath_destroy)(icp.cp.src);
				}
				if (icp.f & CBD_FLAG_FORCE)
					CSONPATH_REMOVE(icp.cp.fallback);
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "foreach-ref")) {
			size_t self = cbd->ilst_l;	/* AVANT l'add */
			struct cbd_inst ifr = {.t = CBD_FOREACH_REF};
			CSONPATH_JSON ptc = CSONPATH_AT(line, 3);
			CSONPATH_AUTO CSONPATH_JSON body_aliases =
				cbd_make_aliases(cbd_foreach_alias_defs,
						 sizeof cbd_foreach_alias_defs /
						 sizeof cbd_foreach_alias_defs[0]);

			if (!body_aliases) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
			CBD_COMPILE_PATH(cbd, ifr.foreach.src,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			if (!ifr.foreach.src)
				goto broken;
			if (ptc != CSONPATH_NULL) {
				CBD_COMPILE_PATH(cbd, ifr.foreach.path_to_count,
						CBD_GET_STR_STRICT(ptc), aliases);
				if (!ifr.foreach.path_to_count) {
					CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.src);
					goto broken;
				}
			}
			if (cbd_add_inst(cbd, ifr) < 0) {
				if (ptc != CSONPATH_NULL)
					CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.path_to_count);
				CSONPATH_FUNC(csonpath_destroy)(ifr.foreach.src);
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
			if (cbd_compile_block(cbd, CSONPATH_AT(line, 2),
					      body_aliases) < 0)
				goto broken;	/* the instruction is in ilst */
			/* re-fetch: the body may have reallocated ilst */
			cbd->ilst[self].foreach.next_inst = (int)cbd->ilst_l;
		} else if (!strcmp(s, "mk-array") || !strcmp(s, "mk-object")) {
			struct cbd_inst imk = {
				.t = !strcmp(s, "mk-array") ? CBD_MK_ARRAY
							    : CBD_MK_OBJECT
			};

			CBD_COMPILE_PATH(cbd, imk.path,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = imk.path;
			if (!imk.path)
				goto broken;
			if (cbd_add_inst(cbd, imk) < 0) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns path */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "set") || !strcmp(s, "change-val")) {
			struct cbd_inst iset = {.t = CBD_SET};

			if (CSONPATH_ARRAY_LENGTH(line) < 3) {
				cbd_fail_rule(cbd, idx, "set needs a value");
				goto broken;
			}
			CBD_COMPILE_PATH(cbd, iset.set.dst,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = iset.set.dst;
			if (!iset.set.dst)
				goto broken;
			/* Owned constant: the rule tree does not have to outlive
			 * the program, and update_or_create() only borrows it. */
			iset.set.value = CSONPATH_INREF(CSONPATH_AT(line, 2));
			if (cbd_add_inst(cbd, iset) < 0) {
				CSONPATH_REMOVE(iset.set.value);
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "rm")) {
			struct cbd_inst irm = {.t = CBD_RM};

			CBD_COMPILE_PATH(cbd, irm.path,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = irm.path;
			if (!irm.path)
				goto broken;
			if (cbd_add_inst(cbd, irm) < 0) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns path */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "cbd_script")) {
			struct cbd_inst icb = {.t = CBD_SCRIPT};
			CBD_AUTO_FREE struct cbd *sub = NULL;
			CSONPATH_AUTO CSONPATH_JSON script_aliases =
				cbd_make_aliases(cbd_script_alias_defs,
						 sizeof cbd_script_alias_defs /
						 sizeof cbd_script_alias_defs[0]);

			if (!script_aliases) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
			CBD_COMPILE_PATH(cbd, icb.csonpath_cbd.path,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = icb.csonpath_cbd.path;
			if (!icb.csonpath_cbd.path)
				goto broken;
			sub = cbd_new_with_aliases(CSONPATH_AT(line, 2),
						   script_aliases);
			if (!sub) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy owns path */
			}
			if (sub->err != CBD_EOK) {
				cbd_propagate_error(cbd, sub,
						   "cbd_script: invalid sub-program");
				goto broken;	/* to_destroy owns path */
			}
			icb.csonpath_cbd.sub = sub;
			if (cbd_add_inst(cbd, icb) < 0) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;	/* to_destroy owns path */
			}
			sub = NULL;	/* ownership transferred to ilst */
			to_destroy = NULL;
		} else if (!strcmp(s, "if-type")) {
			struct cbd_inst iif = {.t = CBD_IF_TYPE};
			CSONPATH_JSON els = CSONPATH_AT(line, 4);
			size_t self = cbd->ilst_l;

			CBD_COMPILE_PATH(cbd, iif.if_type.path,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = iif.if_type.path;
			if (!iif.if_type.path) goto broken;
			iif.if_type.type = cbd_parse_type(CSONPATH_AT(line, 2));
			if (iif.if_type.type < 0) {
				cbd_fail_rule(cbd, idx, "if-type: invalid type");
				goto broken;
			}
			if (cbd_add_inst(cbd, iif) < 0) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
			to_destroy = NULL;
			if (cbd_compile_block(cbd, CSONPATH_AT(line, 3),
					      aliases) < 0) goto broken;
			iif.if_type.next_inst = (int)cbd->ilst_l;
			if (els != CSONPATH_NULL &&
			    cbd_compile_block(cbd, els, aliases) < 0)
				goto broken;
			iif.if_type.end_inst = (int)cbd->ilst_l;
			iif.tp = cbd->labels[iif.t];
			cbd->ilst[self] = iif;
		} else if (!strcmp(s, "if-empty")) {
			struct cbd_inst iif = {.t = CBD_IF_EMPTY};
			CSONPATH_JSON els = CSONPATH_AT(line, 3);
			size_t self = cbd->ilst_l;

			CBD_COMPILE_PATH(cbd, iif.if_type.path,
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)),
					aliases);
			to_destroy = iif.if_type.path;
			if (!iif.if_type.path) goto broken;
			if (cbd_add_inst(cbd, iif) < 0) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
			to_destroy = NULL;
			if (cbd_compile_block(cbd, CSONPATH_AT(line, 2),
					      aliases) < 0) goto broken;
			iif.if_type.next_inst = (int)cbd->ilst_l;
			if (els != CSONPATH_NULL &&
			    cbd_compile_block(cbd, els, aliases) < 0)
				goto broken;
			iif.if_type.end_inst = (int)cbd->ilst_l;
			iif.tp = cbd->labels[iif.t];
			cbd->ilst[self] = iif;
		} else if (!strcmp(s, "fail")) {
			struct cbd_inst ifail = {.t = CBD_FAIL};
			CSONPATH_JSON msg = CSONPATH_AT(line, 1);

			if (!CBD_GET_STR_STRICT(msg)) {
				cbd_fail_rule(cbd, idx,
					     "fail: message must be a string");
				goto broken;
			}
			ifail.json = CSONPATH_INREF(msg);
			if (cbd_add_inst(cbd, ifail) < 0) {
				CSONPATH_REMOVE(ifail.json);
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
		}
#define CBD_EXTRA_TOK(name, rule_code)					\
		else if (!strcmp(s, #name)) {				\
			struct cbd_inst icb = {.t = CBD_SCRIPT};		\
			CBD_AUTO_FREE struct cbd *sub = NULL;	\
									\
			CBD_COMPILE_PATH(cbd, icb.csonpath_cbd.path,	\
					CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)), \
					aliases);			\
			to_destroy = icb.csonpath_cbd.path;		\
			if (!icb.csonpath_cbd.path)			\
				goto broken;				\
			CSONPATH_JSON rule_json = CSONPATH_NULL;	\
			rule_code;					\
			sub = cbd_new(rule_json);		\
			CSONPATH_REMOVE(rule_json);			\
			if (!sub) {					\
				cbd_fail(cbd, CBD_ENOMEM, NULL);		\
				goto broken;	/* to_destroy owns path */ \
			}						\
			if (sub->err != CBD_EOK) {			\
				cbd_propagate_error(cbd, sub,		\
						   "cbd_script: invalid sub-program"); \
				goto broken;	/* to_destroy owns path */ \
			}						\
			icb.csonpath_cbd.sub = sub;			\
			if (cbd_add_inst(cbd, icb) < 0) {			\
				cbd_fail(cbd, CBD_ENOMEM, NULL);		\
				goto broken;	/* to_destroy owns path */ \
			}						\
			sub = NULL;	/* ownership transferred to ilst */ \
			to_destroy = NULL;				\
		}
#include "cbd-extra.h"
		else {
			/* CSONPATH_INREF must hand back an owned handle: backends
			 * with refcounts return the same object incremented, the
			 * Rust backend (no refcount) returns a clone. */
			CSONPATH_JSON owned = CSONPATH_INREF(line);

			if (cbd_add_inst(cbd, (struct cbd_inst){
						.t = CBD_UNKNOW,
						.json = owned}) < 0) {
				CSONPATH_REMOVE(owned);
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				goto broken;
			}
		}
	}
	if (cbd_add_inst(cbd, (struct cbd_inst){.t = CBD_END}) < 0) {
		cbd_fail(cbd, CBD_ENOMEM, NULL);
		return -1;
	}
	return 0;

broken:
	if (cbd->err == CBD_EOK)
		cbd_fail(cbd, CBD_ERULES, "invalid rules");
	CSONPATH_FUNC(csonpath_destroy)(to_destroy);
	return -1;
}

static int cbd_compile_ex(struct cbd cbd[static 1], CSONPATH_JSON in,
			  CSONPATH_JSON aliases)
{
	struct cbd_inst bind = {.t = CBD_END};

	cbd_destroy(cbd);
	/* Bind the handler table first: the labels live inside cbd_run_, so
	 * that is the only place their addresses can be taken.  On this
	 * first call cbd_run_ only fills cbd->labels and returns; every
	 * instruction then gets its ->tp in cbd_add_inst. */
	if (cbd_run_(cbd, &bind, NULL, NULL, NULL) < 0)
		return -1;
	if (cbd_compile_block(cbd, in, aliases) < 0) {
		/*
		 * A half-built program is not safe to walk: the first
		 * instruction becomes the CBD_BROKEN sentinel (its resources
		 * are released here).  cbd->ilst_l and the following
		 * instructions stay intact; cbd_destroy will release them all.
		 * cbd->errmsg (the real compile error) must survive until
		 * pycbd_raise.
		 */
		if (cbd->ilst_l) {
			cbd_destroy_inst(&cbd->ilst[0]);
			cbd->ilst[0] = (struct cbd_inst){
				.t = CBD_BROKEN,
				.tp = cbd->labels[CBD_BROKEN]
			};
		} else if (cbd_add_inst(cbd, (struct cbd_inst){.t = CBD_BROKEN}) < 0) {
			cbd_fail(cbd, CBD_ENOMEM, NULL);
		}
		return -1;
	}
	return 0;
}

static int cbd_compile(struct cbd cbd[static 1], CSONPATH_JSON in)
{
	return cbd_compile_ex(cbd, in, CSONPATH_NULL);
}

static int cbd_run_(struct cbd cbd[static 1], struct cbd_inst ist[static 1], CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (ist->t == CBD_BROKEN) {
		return -1;
	}

	/*
	 * cbd_compile calls us once, with a detached CBD_END, to bind the
	 * handler table: the labels are function-scoped, so this is the
	 * only place their addresses can be taken.  Nothing runs on that
	 * call; the per-instruction ->tp is then filled by cbd_add_inst.
	 */
	if (!cbd->relocated) {
		cbd->labels[CBD_BROKEN] = &&l_broken;
		cbd->labels[CBD_CP] = &&l_cp;
		cbd->labels[CBD_FOREACH_REF] = &&l_foreach;
		cbd->labels[CBD_IF_TYPE] = &&l_if_type;
		cbd->labels[CBD_IF_EMPTY] = &&l_if_empty;
		cbd->labels[CBD_END] = &&l_end;
		cbd->labels[CBD_UNKNOW] = &&l_unknow;
		cbd->labels[CBD_MK_ARRAY] = &&l_mk_array;
		cbd->labels[CBD_MK_OBJECT] = &&l_mk_object;
		cbd->labels[CBD_RM] = &&l_rm;
		cbd->labels[CBD_SET] = &&l_set;
		cbd->labels[CBD_SCRIPT] = &&l_script;
		cbd->labels[CBD_FAIL] = &&l_fail;

		cbd->relocated = 1;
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
			if (ist->f & CBD_FLAG_MULT_SRCS) {
				if (mult_pos >= ist->cp.nb_srcs)
					goto cp_fallback;
				cp_src = ist->cp.srcs[mult_pos++];
			} else {
				cp_src = ist->cp.src;
			}
				
			r = csp_find_first(cp_src, in, extra_roots);
			if (CSONPATH_EXCEPTION_OCCURRED()) {
				cbd_fail(cbd, CBD_ERUN, "path evaluation failed");
				return -1;
			}
			if (!CSONPATH_IS_NULL(r)) {
				found = 1;
				if (csp_update_or_create(ist->cp.dst, out, r,
							 extra_roots) < 0 ||
				    CSONPATH_EXCEPTION_OCCURRED()) {
					cbd_fail(cbd, CBD_ERUN, "copy failed");
					return -1;
				}
			} else if (ist->f & CBD_FLAG_MULT_SRCS) {
				goto cp_again;
			}
		cp_fallback:
			if (!found && (ist->f & CBD_FLAG_FORCE)) {
				if (csp_update_or_create(ist->cp.dst, out,
							 ist->cp.fallback,
							 extra_roots) < 0 ||
				    CSONPATH_EXCEPTION_OCCURRED()) {
					cbd_fail(cbd, CBD_ERUN, "force-cp failed");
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
				cbd_fail(cbd, CBD_ERUN, "path evaluation failed");
				return -1;
			}
			if (ist->foreach.path_to_count) {
				/* borrowed: never wrap in CSONPATH_AUTO */
				CSONPATH_JSON to_cnt =
					csp_find_first(ist->foreach.path_to_count,
						       out, extra_roots);
				if (CSONPATH_EXCEPTION_OCCURRED()) {
					cbd_fail(cbd, CBD_ERUN,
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
					cbd_fail(cbd, CBD_ENOMEM, NULL);
					return -1;
				}
				l = CSONPATH_ARRAY_LENGTH(elems);
				for (i = 0; i < l; ++i) {
					CSONPATH_JSON el = CSONPATH_AT(elems, i);
					CSONPATH_AUTO CSONPATH_JSON idx = NULL;

					CSONPATH_ARRAY_CLEAR(roots);
					idx = CSONPATH_NEW_INT(i + start);
					if (!idx) {
						cbd_fail(cbd, CBD_ENOMEM, NULL);
						return -1;
					}
					CSONPATH_ARRAY_APPEND(roots, idx);
					CSONPATH_ARRAY_APPEND(roots, el);
					if (CSONPATH_EXCEPTION_OCCURRED()) {
						cbd_fail(cbd, CBD_ENOMEM, NULL);
						return -1;
					}

					/* stops on the body's CBD_END */
					if (cbd_run_(cbd, ist + 1, in, out, roots) < 0)
						return -1;
				}
			}

			/* body finished, or empty: skip the block */
			ist = cbd->ilst + ist->foreach.next_inst;
		}
		/* dispatch outside of `elems` scope: an indirect goto must
		 * not jump out of a cleanup variable's scope. */
		goto *ist->tp;

l_mk_array:
l_mk_object:
		{
			CSONPATH_AUTO CSONPATH_JSON empty =
				ist->t == CBD_MK_ARRAY ? CSONPATH_NEW_ARRAY()
						      : CSONPATH_NEW_OBJECT();

			if (!empty) {
				cbd_fail(cbd, CBD_ENOMEM, NULL);
				return -1;
			}
			if (csp_update_or_create(ist->path, out, empty,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				cbd_fail(cbd, CBD_ERUN,
					ist->t == CBD_MK_ARRAY ? "mk-array failed"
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
			cbd_fail(cbd, CBD_ERUN,
				"rm: separate output is not supported");
			return -1;
		}
		if (csp_remove(ist->path, out, extra_roots) < 0 ||
		    CSONPATH_EXCEPTION_OCCURRED()) {
			cbd_fail(cbd, CBD_ERUN, "rm failed");
			return -1;
		}
		++ist;
		goto *ist->tp;

l_set:
			if (csp_update_or_create(ist->set.dst, out, ist->set.value,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				cbd_fail(cbd, CBD_ERUN, "set failed");
				return -1;
			}
			++ist;
			goto *ist->tp;

l_script:
		{
			struct cbd *sub = ist->csonpath_cbd.sub;

			sub->unknow_callback = cbd->unknow_callback;
			sub->udata = cbd->udata;
			if (csp_csonpath_cbd(ist->csonpath_cbd.path, out,
					    sub, extra_roots) < 0) {
				cbd_propagate_error(cbd, sub, "cbd_script failed");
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
				cbd_fail(cbd, CBD_ERUN, "path evaluation failed");
				return -1;
			}
			if (cbd_type_matches(ist->if_type.type, value)) {
				if (cbd_run_(cbd, ist + 1, in, out, extra_roots) < 0)
					return -1;
			} else if (ist->if_type.next_inst != ist->if_type.end_inst) {
				if (cbd_run_(cbd, cbd->ilst + ist->if_type.next_inst,
					    in, out, extra_roots) < 0)
					return -1;
			}
			/* skips the then block (and the else block if present) */
			ist = cbd->ilst + ist->if_type.end_inst;
			goto *ist->tp;
		}

l_unknow:
			if (cbd->unknow_callback &&
			    cbd->unknow_callback(cbd, ist->json,
						in, out, extra_roots) < 0) {
				cbd_fail(cbd, CBD_ECALLBACK, "callback failed");
				return -1;
			}
			++ist;
			goto *ist->tp;

l_if_empty:
		{
			CSONPATH_JSON value = csp_find_first(ist->if_type.path,
							     in, extra_roots);

			if (CSONPATH_EXCEPTION_OCCURRED()) {
				cbd_fail(cbd, CBD_ERUN, "path evaluation failed");
				return -1;
			}
			if (CSONPATH_IS_ARRAY(value) &&
			    CSONPATH_ARRAY_LENGTH(value) == 0) {
				if (cbd_run_(cbd, ist + 1, in, out, extra_roots) < 0)
					return -1;
			} else if (ist->if_type.next_inst != ist->if_type.end_inst) {
				if (cbd_run_(cbd, cbd->ilst + ist->if_type.next_inst,
					    in, out, extra_roots) < 0)
					return -1;
			}
			/* skips the then block (and the else block if present) */
			ist = cbd->ilst + ist->if_type.end_inst;
			goto *ist->tp;
		}

l_fail:
	cbd_fail(cbd, CBD_EFAIL, CBD_GET_STR_STRICT(ist->json));
	return -1;

l_end:
	return 0;
}

static int cbd_run(struct cbd cbd[static 1], CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (CSONPATH_IS_NULL(out))
		out = in;
	if (!cbd->ilst) {
		cbd_fail(cbd, CBD_ENOMEM, NULL);
		return -1;
	}
	if (cbd->ilst->t == CBD_BROKEN)
		return -1;	/* keep the compile error */
	cbd_clear_error(cbd);
	CSONPATH_CLEAR_EXCEPTION();
	return cbd_run_(cbd, cbd->ilst, in, out, extra_roots);
}

static void cbd_destroy(struct cbd cbd[static 1])
{
	for (size_t i = 0; i < cbd->ilst_l; ++i)
		cbd_destroy_inst(&cbd->ilst[i]);

	free(cbd->ilst);
	free(cbd->errmsg);
	*cbd = (struct cbd){};
}

/*
 * csonpath_cbd: csonpath -> csonpathBetterDeal.
 *
 * Same traversal as csonpath_update_or_create_callback, but the host
 * callback is replaced by the native execution of a csonpathBetterDeal sub-program.
 * The current value and the slot are exposed to the sub-program through
 * extra roots:
 *   $1 = current value (null when the leaf does not exist)
 *   $2 = key/index of the slot in the parent
 *   $3... = enclosing extra roots (cjp->extra_roots)
 *
 * The sub-program writes the slot with $[$2], without a temporary document.
 */
static int cbd_csonpath_cbd_match(struct cbd cbd[static 1],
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
		cbd_fail(cbd, CBD_ERUN, "csonpath_cbd: cannot write the root");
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
		cbd_fail(cbd, CBD_ENOMEM, NULL);
		return -1;
	}

	CSONPATH_ARRAY_APPEND(roots, cur);
	if (ci->type == CSONPATH_STR)
		key = CSONPATH_NEW_STR(ci->key);
	else
		key = CSONPATH_NEW_INT(ci->idx);
	if (!key) {
		cbd_fail(cbd, CBD_ENOMEM, NULL);
		return -1;
	}
	CSONPATH_ARRAY_APPEND(roots, key);

	if (!CSONPATH_IS_NULL(extra_roots)) {
		l = CSONPATH_ARRAY_LENGTH(extra_roots);
		for (i = 0; i < l; ++i)
			CSONPATH_ARRAY_APPEND(roots, CSONPATH_AT(extra_roots, i));
	}
	if (CSONPATH_EXCEPTION_OCCURRED()) {
		cbd_fail(cbd, CBD_ENOMEM, NULL);
		return -1;
	}

	return cbd_run(cbd, parent, parent, roots);
}

/*
 * csonpath_cbd(cjp, doc, cbd): third csonpath_do.h instantiation,
 * modelled on update_or_create_callback.
 *
 * - write traversal (creates missing intermediate containers);
 * - re-fetch the current element after each sub-program;
 * - extra roots read from cjp->extra_roots, set by csp_csonpath_cbd().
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
#define CSONPATH_DO_FUNC_NAME cbd
#define CSONPATH_DO_RETURN						\
    if (need_reloop && tmp == value) {					\
	*need_reloop = 1;						\
    }									\
    if (cbd_csonpath_cbd_match(cbd, ctx, child_info, tmp,			\
			     (CSONPATH_JSON)cjp->extra_roots) < 0)	\
	return -1;							\
    return 1;

#define CSONPATH_DO_EXTRA_ARGS						\
	, struct cbd *cbd
#define CSONPATH_DO_EXTRA_ARGS_IN					\
	, cbd, &(struct csonpath_child_info ){}, NULL
#define CSONPATH_DO_EXTRA_ARGS_NEESTED					\
	, cbd,								\
	CSONPATH_FUNC(csonpath_child_info_set)(&(struct csonpath_child_info ){}, \
					       tmp, (intptr_t)key_idx),	\
	&need_reloop_in
#define CSONPATH_DO_EXTRA_ARGS_FIND_ALL					\
	, cbd, child_info, need_reloop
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
	cbd_fail(cbd, CBD_ERUN, "csonpath_cbd: cannot write the root");	\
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
	csp_csonpath_cbd, int,
	(struct csonpath p[static 1], CSONPATH_JSON doc,
	 struct cbd *cbd, CSONPATH_JSON extra_roots),
	CSONPATH_FUNC(csonpath_cbd)(p, doc, cbd))
