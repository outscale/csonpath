enum {
	CBD_BROKEN,
	CBD_CP,
	CBD_FOREACH_REF,
	CBD_END,
	CBD_UNKNOW
};

enum {
	CBD_FLAG_MULT_SRCS = (1 << 0)
};

struct cbd_cpinfo {
	union {
		struct csonpath *src;
		struct csonpath **srcs;
	};
	struct csonpath *dst;
	int nb_srcs;
};

struct cbd_inst {
	int16_t f;
	int16_t t;
	union {
		struct cbd_cpinfo cp;
		struct {
			struct csonpath *src;	/* compilé avec CSONPATH_RETURN_EMPTY_ARRAY */
			struct csonpath *count;	/* path_to_count, ou NULL */
			int next_inst;
		} foreach;
		struct {
			CSONPATH_JSON rules_line;
		} cbd_unknow;
	};
};

struct cbd {
	struct cbd_inst *ilst;
	size_t ilst_l;
	size_t ilst_s;
	void *udata;
	int (*unknow_callback)(struct cbd *, CSONPATH_JSON rules_line, CSONPATH_JSON in,
			       CSONPATH_JSON out, CSONPATH_JSON extra_roots);
};

static inline void cbd_destroy_inst(struct cbd_inst *ist)
{
	switch (ist->t) {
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
		break;

	case CBD_UNKNOW:
		CSONPATH_REMOVE(ist->cbd_unknow.rules_line);
		break;

	case CBD_BROKEN:
		break;
	}	
}

static int cbd_add_inst(struct cbd *cbd, struct cbd_inst inst)
{
	if (cbd->ilst_l >= cbd->ilst_s) {
		size_t new_cap = cbd->ilst_s ? cbd->ilst_s * 2 : 8;

		struct cbd_inst *tmp = realloc(cbd->ilst, new_cap * sizeof(*cbd->ilst));
		if (!tmp)
			return -1;

		cbd->ilst = tmp;
		cbd->ilst_s = new_cap;
	}

	cbd->ilst[cbd->ilst_l++] = inst;
	return 0;
}

#define CBD_TRY(x) if (x) goto broken;

static void cbd_destroy(struct cbd *cbd);

static int cbd_compile_block(struct cbd *cbd, CSONPATH_JSON in)
{
	CSONPATH_JSON line;
	/* this is use to automatically free half done half broken and unpush instructions */
	struct csonpath *to_destroy = NULL;

	*cbd = (struct cbd){}; /* zero init */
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
			struct cbd_inst icp = {.t=CBD_CP};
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

				icp.f |= CBD_FLAG_MULT_SRCS;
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
			CBD_TRY(cbd_add_inst(cbd, icp) < 0);
		} else {
			CBD_TRY(cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_UNKNOW, .cbd_unknow.rules_line=line }) < 0);
			CSONPATH_INREF(line);
		}
	}
	CBD_TRY(cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_END}) < 0);
	return 0;

broken:
	csonpath_destroy(to_destroy);
	return -1;
}

static int cbd_compile(struct cbd *cbd, CSONPATH_JSON in)
{
	*cbd = (struct cbd){};
	if (cbd_compile_block(cbd, in) < 0) {
		cbd_destroy(cbd);
		cbd_add_inst(cbd, (struct cbd_inst){.t = CBD_BROKEN});
		return -1;
	}
	return 0;
}

static int cbd_run_(struct cbd *cbd, CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (CSONPATH_IS_NULL(out))
		out = in;

	struct cbd_inst *ist = cbd->ilst;

	if (ist->t == CBD_BROKEN) {
		return -1;
	}

	for (; ist->t != CBD_END; ++ist) {
		switch (ist->t) {
		case CBD_CP:
		{
			int mult_pos = 0;
			struct csonpath *cp_src;
			CSONPATH_JSON r;

		cp_again:
			if (ist->f & CBD_FLAG_MULT_SRCS) {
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
			else if (ist->f & CBD_FLAG_MULT_SRCS) {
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
		case CBD_UNKNOW:
			if (cbd->unknow_callback)
				cbd->unknow_callback(cbd, ist->cbd_unknow.rules_line,
						    in, out, extra_roots);
		}
	}
	return 0;
}


static void cbd_destroy(struct cbd *cbd)
{
	if (!cbd)
		return;

	for (size_t i = 0; i < cbd->ilst_l; ++i) {
		struct cbd_inst *ist = &cbd->ilst[i];

		cbd_destroy_inst(ist);
	}

	free(cbd->ilst);
	*cbd = (struct cbd){};
}
