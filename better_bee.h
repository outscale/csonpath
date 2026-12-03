#include "csonpath_extra_root.h"

enum {
	BB_BROKEN,
	BB_CP,
	BB_FOREACH_REF,
	BB_END,
	BB_UNKNOW,
	BB_MK_ARRAY,
	BB_MK_OBJECT,
	BB_SET
};

enum {
	BB_FLAG_MULT_SRCS = (1 << 0)
};

struct bb_cpinfo {
	union {
		struct csonpath *src;
		struct csonpath **srcs;
	};
	struct csonpath *dst;
	int nb_srcs;
};

struct bb_inst {
	int16_t f;
	int16_t t;
	union {
		struct bb_cpinfo cp;
		struct {
			struct csonpath *src;	/* compilé avec CSONPATH_RETURN_EMPTY_ARRAY */
			struct csonpath *path_to_count;	/* path_to_count, ou NULL */
			int next_inst;
		} foreach;
		struct csonpath *mk;	/* BB_MK_ARRAY / BB_MK_OBJECT destination */
		struct {
			CSONPATH_JSON value;	/* owned constant from the rule */
			struct csonpath *dst;
		} set;
		struct {
			CSONPATH_JSON rules_line;
		} bb_unknow;
	};
};

enum bb_err {
	BB_EOK = 0,
	BB_ENOMEM,	/* allocation failed */
	BB_ERULES,	/* malformed rule set */
	BB_EPATH,	/* csonpath refused a path at compile time */
	BB_ERUN,	/* csonpath failed while running */
	BB_ECALLBACK,	/* the unknown-rule callback failed */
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
};

static inline void bb_destroy_inst(struct bb_inst ist[static 1])
{
	switch (ist->t) {
	case BB_FOREACH_REF:
		csonpath_destroy(ist->foreach.src);
		csonpath_destroy(ist->foreach.path_to_count);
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
		break;

	case BB_UNKNOW:
		CSONPATH_REMOVE(ist->bb_unknow.rules_line);
		break;

	case BB_MK_ARRAY:
	case BB_MK_OBJECT:
		csonpath_destroy(ist->mk);
		break;

	case BB_SET:
		csonpath_destroy(ist->set.dst);
		CSONPATH_REMOVE(ist->set.value);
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

static void bb_destroy(struct better_bee bb[static 1]);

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
		CSONPATH_JSON inst_name;
		CSONPATH_CLEANUP_STR const char *s = NULL;

		if (!CSONPATH_IS_ARRAY(line)) {
			bb_fail_rule(bb, idx, "expected an array");
			goto broken;
		}
		inst_name = CSONPATH_AT(line, 0);
		if (!CSONPATH_IS_STR(inst_name)) {
			bb_fail_rule(bb, idx, "name must be a string");
			goto broken;
		}
		s = CSONPATH_GET_STR(inst_name);
		if (!s) {
			bb_fail_rule(bb, idx, "name is not valid UTF-8");
			goto broken;
		}
		if (!strcmp(s, "cp")) {
			struct bb_inst icp = {.t=BB_CP};
			CSONPATH_JSON src = CSONPATH_AT(line, 1);
			struct csonpath *dst;

			BB_COMPILE_PATH(bb, dst,
					CSONPATH_GET_STR(CSONPATH_AT(line, 2)));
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
							CSONPATH_GET_STR(CSONPATH_AT(src, i)));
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
						CSONPATH_GET_STR(src));
				if (!icp.cp.src)
					goto broken;
			}
			icp.cp.dst = dst;
			if (bb_add_inst(bb, icp) < 0) {
				if (icp.f & BB_FLAG_MULT_SRCS) {
					for (int i = 0; i < icp.cp.nb_srcs; ++i)
						CSONPATH_FUNC(csonpath_destroy)(icp.cp.srcs[i]);
					free(icp.cp.srcs);
				} else {
					CSONPATH_FUNC(csonpath_destroy)(icp.cp.src);
				}
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "foreach-ref")) {
			size_t self = bb->ilst_l;	/* AVANT l'add */
			struct bb_inst ifr = {.t = BB_FOREACH_REF};
			CSONPATH_JSON ptc = CSONPATH_AT(line, 3);

			BB_COMPILE_PATH(bb, ifr.foreach.src,
					CSONPATH_GET_STR(CSONPATH_AT(line, 1)));
			if (!ifr.foreach.src)
				goto broken;
			if (ptc != CSONPATH_NULL) {
				BB_COMPILE_PATH(bb, ifr.foreach.path_to_count,
						CSONPATH_GET_STR(ptc));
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
				goto broken;	/* l'inst est dans ilst */
			/* re-fetch : le body a realloc */
			bb->ilst[self].foreach.next_inst = (int)bb->ilst_l;
		} else if (!strcmp(s, "mk-array") || !strcmp(s, "mk-object")) {
			struct bb_inst imk = {
				.t = !strcmp(s, "mk-array") ? BB_MK_ARRAY
							    : BB_MK_OBJECT
			};

			BB_COMPILE_PATH(bb, imk.mk,
					CSONPATH_GET_STR(CSONPATH_AT(line, 1)));
			to_destroy = imk.mk;
			if (!imk.mk)
				goto broken;
			if (bb_add_inst(bb, imk) < 0) {
				bb_fail(bb, BB_ENOMEM, NULL);
				goto broken;	/* to_destroy still owns dst */
			}
			to_destroy = NULL;
		} else if (!strcmp(s, "set") || !strcmp(s, "change-val")) {
			struct bb_inst iset = {.t = BB_SET};

			if (CSONPATH_ARRAY_LENGTH(line) < 3) {
				bb_fail_rule(bb, idx, "set needs a value");
				goto broken;
			}
			BB_COMPILE_PATH(bb, iset.set.dst,
					CSONPATH_GET_STR(CSONPATH_AT(line, 1)));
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
		} else {
			/* CSONPATH_INREF must hand back an owned handle: backends
			 * with refcounts return the same object incremented, the
			 * Rust backend (no refcount) returns a clone. */
			CSONPATH_JSON owned = CSONPATH_INREF(line);

			if (bb_add_inst(bb, (struct bb_inst){
						.t = BB_UNKNOW,
						.bb_unknow.rules_line = owned}) < 0) {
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
	bb_destroy(bb);
	if (bb_compile_block(bb, in) < 0) {
		/*
		 * Un programme à moitié construit n'est pas sûr à parcourir :
		 * la première instruction devient le sentinel BB_BROKEN (ses
		 * ressources sont libérées ici).  bb->ilst_l et les
		 * instructions suivantes restent intacts : bb_destroy les
		 * libérera toutes.  bb->errmsg (la vraie erreur de compile)
		 * doit survivre jusqu'à pybb_raise.
		 */
		if (bb->ilst_l) {
			bb_destroy_inst(&bb->ilst[0]);
			bb->ilst[0] = (struct bb_inst){.t = BB_BROKEN};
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

	for (; ist->t != BB_END; ++ist) {
		switch (ist->t) {
		case BB_CP:
		{
			int mult_pos = 0;
			struct csonpath *cp_src;
			CSONPATH_JSON r;

		cp_again:
			if (ist->f & BB_FLAG_MULT_SRCS) {
				if (mult_pos >= ist->cp.nb_srcs)
					break;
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
				if (csp_update_or_create(ist->cp.dst, out, r,
							 extra_roots) < 0 ||
				    CSONPATH_EXCEPTION_OCCURRED()) {
					bb_fail(bb, BB_ERUN, "copy failed");
					return -1;
				}
			} else if (ist->f & BB_FLAG_MULT_SRCS) {
				goto cp_again;
			}
			break;
		}
		
		case BB_FOREACH_REF:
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

					/* s'arrête sur le BB_END du body */
					if (bb_run_(bb, ist + 1, in, out, roots) < 0)
						return -1;
				}
			}

			/* body fini, ou vide : saute le bloc ; -1 = le ++ist du for */
			ist = bb->ilst + ist->foreach.next_inst - 1;
			break;
		}
		case BB_MK_ARRAY:
		case BB_MK_OBJECT:
		{
			CSONPATH_AUTO CSONPATH_JSON empty =
				ist->t == BB_MK_ARRAY ? CSONPATH_NEW_ARRAY()
						      : CSONPATH_NEW_OBJECT();

			if (!empty) {
				bb_fail(bb, BB_ENOMEM, NULL);
				return -1;
			}
			if (csp_update_or_create(ist->mk, out, empty,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN,
					ist->t == BB_MK_ARRAY ? "mk-array failed"
							      : "mk-object failed");
				return -1;
			}
			break;
		}
		case BB_SET:
			if (csp_update_or_create(ist->set.dst, out, ist->set.value,
						 extra_roots) < 0 ||
			    CSONPATH_EXCEPTION_OCCURRED()) {
				bb_fail(bb, BB_ERUN, "set failed");
				return -1;
			}
			break;
		case BB_UNKNOW:
			if (bb->unknow_callback &&
			    bb->unknow_callback(bb, ist->bb_unknow.rules_line,
						in, out, extra_roots) < 0) {
				bb_fail(bb, BB_ECALLBACK, "callback failed");
				return -1;
			}
			break;
		}
	}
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
		return -1;	/* garde l'erreur de compile */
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
