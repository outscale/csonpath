enum {
	BB_BROKEN,
	BB_CP,
	BB_FOREACH_REF,
	BB_END,
	BB_UNKNOW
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
		struct {
			CSONPATH_JSON rules_line;
		} bb_unknow;
	};
};

struct better_bee {
	struct bb_inst *ilst;
	size_t ilst_l;
	size_t ilst_s;
	void *udata;
	int (*unknow_callback)(struct better_bee *, CSONPATH_JSON rules_line, CSONPATH_JSON in,
			       CSONPATH_JSON out, CSONPATH_JSON extra_roots);
};

static inline void bb_destroy_inst(struct bb_inst *ist)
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

	case BB_BROKEN:
		break;
	}	
}

static int bb_add_inst(struct better_bee *bb, struct bb_inst inst)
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

#define BB_TRY(x) if (x) goto broken;

static void bb_destroy(struct better_bee *bb);

static int bb_compile_block(struct better_bee *bb, CSONPATH_JSON in)
{
	CSONPATH_JSON line;
	/* this is use to automatically free half done half broken and unpush instructions */
	struct csonpath *to_destroy = NULL;

	if (!CSONPATH_IS_ARRAY(in))
		goto broken;

	CSONPATH_FOREACH_ARRAY(in, line, idx) {
		const char *s;
		CSONPATH_JSON inst_name = CSONPATH_AT(line, 0);

		if (!CSONPATH_IS_STR(inst_name))
		        goto broken;
		s = CSONPATH_GET_STR(inst_name);
		if (!s)
			goto cp_ok;
		if (!strcmp(s, "cp")) {
			struct bb_inst icp = {.t=BB_CP};
			CSONPATH_JSON src = CSONPATH_AT(line, 1);
			struct csonpath *dst = csonpath_new(CSONPATH_GET_STR(CSONPATH_AT(line, 2)));
			to_destroy = dst;

			if (!dst)
				goto broken;
			if (CSONPATH_IS_ARRAY(src)) {
				int l = CSONPATH_ARRAY_LENGTH(src);
				if (!l)
					goto broken;
				struct csonpath **srcs = malloc(l * sizeof *srcs);

				icp.f |= BB_FLAG_MULT_SRCS;
				if (!srcs)
					goto broken;
				for (int i = 0; i < l; ++i) {
					srcs[i] = csonpath_new(CSONPATH_GET_STR(CSONPATH_AT(src, i)));
					if (!srcs[i]) {
						for (--i; i >= 0; --i) {
							csonpath_destroy(srcs[i]);
						}
						free(srcs);
						goto broken;
					}
				}
				icp.cp.nb_srcs = l;
				icp.cp.srcs = srcs;
			} else {
				icp.cp.src = csonpath_new(CSONPATH_GET_STR(src));
				if (!icp.cp.src)
					goto broken;
			}
		cp_ok:
			icp.cp.dst = dst;
			to_destroy = NULL;
			BB_TRY(bb_add_inst(bb, icp) < 0);
		} else if (!strcmp(s, "foreach-ref")) {
			size_t self = bb->ilst_l;	/* AVANT l'add */
			struct bb_inst ifr = {.t = BB_FOREACH_REF};
			CSONPATH_JSON ptc = CSONPATH_AT(line, 3);

			ifr.foreach.src = csonpath_new(CSONPATH_GET_STR(CSONPATH_AT(line, 1)));
			if (!ifr.foreach.src)
				goto broken;
			if (ptc != CSONPATH_NULL) {
				ifr.foreach.path_to_count = csonpath_new(CSONPATH_GET_STR(ptc));
				if (!ifr.foreach.path_to_count) {
					csonpath_destroy(ifr.foreach.src);
					goto broken;
				}
			}
			if (bb_add_inst(bb, ifr) < 0) {
				if (ptc != CSONPATH_NULL)
					csonpath_destroy(ifr.foreach.path_to_count);
				csonpath_destroy(ifr.foreach.src);
				goto broken;	/* + free src/count locaux */
			}
			if (bb_compile_block(bb, CSONPATH_AT(line, 2)) < 0)
				goto broken;	/* l'inst est dans ilst */
			/* re-fetch : le body a realloc */
			bb->ilst[self].foreach.next_inst = (int)bb->ilst_l;
		} else {
			BB_TRY(bb_add_inst(bb, (struct bb_inst){.t=BB_UNKNOW, .bb_unknow.rules_line=line }) < 0);
			CSONPATH_INREF(line);
		}
	}
	BB_TRY(bb_add_inst(bb, (struct bb_inst){.t=BB_END}) < 0);
	return 0;

broken:
	csonpath_destroy(to_destroy);
	return -1;
}

static int bb_compile(struct better_bee *bb, CSONPATH_JSON in)
{
	*bb = (struct better_bee){};
	if (bb_compile_block(bb, in) < 0) {
		bb_destroy(bb);
		bb_add_inst(bb, (struct bb_inst){.t = BB_BROKEN});
		return -1;
	}
	return 0;
}

static int bb_run_(struct better_bee *bb, struct bb_inst *ist, CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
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
				
			if (extra_roots) {
				cp_src->extra_roots = extra_roots;
				ist->cp.dst->extra_roots = extra_roots;
			}
			r = csonpath_find_first(cp_src, in);
			if (!CSONPATH_IS_NULL(r))
				csonpath_update_or_create(ist->cp.dst, out, r);
			else if (ist->f & BB_FLAG_MULT_SRCS) {
				cp_src->extra_roots = CSONPATH_NULL;
				ist->cp.dst->extra_roots = CSONPATH_NULL;
				goto cp_again;
			}

			if (extra_roots) { /* reset to NULL */
				cp_src->extra_roots = CSONPATH_NULL;
				ist->cp.dst->extra_roots = CSONPATH_NULL;
			}
			break;
		}
		
		case BB_FOREACH_REF:
		{
			CSONPATH_JSON elems;
			size_t start = 0, l, i;

			/* nested : $1/$2 du niveau parent dans src et path_to_count */
			if (!CSONPATH_IS_NULL(extra_roots)) {
				ist->foreach.src->extra_roots = extra_roots;
				if (ist->foreach.path_to_count)
					ist->foreach.path_to_count->extra_roots = extra_roots;
			}
			elems = csonpath_find_all(ist->foreach.src, in);
			if (ist->foreach.path_to_count) {
				CSONPATH_JSON to_cnt =
					csonpath_find_first(ist->foreach.path_to_count, out);
				if (to_cnt != CSONPATH_NULL && CSONPATH_IS_ARRAY(to_cnt))
					start = CSONPATH_ARRAY_LENGTH(to_cnt);
			}
			if (!CSONPATH_IS_NULL(extra_roots)) {
				ist->foreach.src->extra_roots = CSONPATH_NULL;
				if (ist->foreach.path_to_count)
					ist->foreach.path_to_count->extra_roots = CSONPATH_NULL;
			}

			if (!CSONPATH_IS_NULL(elems)) {
				CSONPATH_JSON roots = CSONPATH_NEW_ARRAY();

				l = CSONPATH_ARRAY_LENGTH(elems);
				for (i = 0; i < l; ++i) {
					CSONPATH_JSON el = CSONPATH_AT(elems, i);
					CSONPATH_JSON idx;

					CSONPATH_ARRAY_CLEAR(roots);
					idx = CSONPATH_NEW_INT(i + start);
					CSONPATH_ARRAY_APPEND(roots, idx);
					CSONPATH_ARRAY_APPEND(roots, el);
					CSONPATH_REMOVE(idx);

					/* s'arrête sur le BB_END du body */
					if (bb_run_(bb, ist + 1, in, out, roots) < 0) {
						CSONPATH_REMOVE(roots);
						CSONPATH_REMOVE(elems);
						return -1;
					}
				}
				CSONPATH_REMOVE(roots);
				CSONPATH_REMOVE(elems);
			}

			/* body fini, ou vide : saute le bloc ; -1 = le ++ist du for */
			ist = bb->ilst + ist->foreach.next_inst - 1;
			break;
		}
		case BB_UNKNOW:
			if (bb->unknow_callback &&
			    bb->unknow_callback(bb, ist->bb_unknow.rules_line,
						in, out, extra_roots) < 0)
				return -1;
			break;
		}
	}
	return 0;
}

static int bb_run(struct better_bee *bb, CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (CSONPATH_IS_NULL(out))
		out = in;
	
	struct bb_inst *ist = bb->ilst;

	return bb_run_(bb, ist, in, out, extra_roots);
}

static void bb_destroy(struct better_bee *bb)
{
	if (!bb)
		return;

	for (size_t i = 0; i < bb->ilst_l; ++i) {
		struct bb_inst *ist = &bb->ilst[i];

		bb_destroy_inst(ist);
	}

	free(bb->ilst);
	*bb = (struct better_bee){};
}
