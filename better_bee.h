enum {
	BB_BROKEN,
	BB_CP,
	BB_END,
	BB_UNKNOW
};

struct bb_cpinfo {
	struct csonpath *src;
	struct csonpath *dst;
};

struct bb_inst {
	int t;
	union {
		struct bb_cpinfo cp;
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
	case BB_CP:
		csonpath_destroy(ist->cp.src);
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

static int bb_compile(struct better_bee *bb, CSONPATH_JSON in)
{
	CSONPATH_JSON line;

	*bb = (struct better_bee){}; /* zero init */
	if (!CSONPATH_IS_ARRAY(in))
		goto broken;

	CSONPATH_FOREACH_ARRAY(in, line, idx) {
		const char *s;
		CSONPATH_JSON inst_name = CSONPATH_AT(line, 0);

		if (!CSONPATH_IS_STR(inst_name))
		        goto broken;
		s = CSONPATH_GET_STR(inst_name);
		if (!s)
			goto broken;
		if (!strcmp(s, "cp")) {
			struct csonpath *src = csonpath_new(CSONPATH_GET_STR(CSONPATH_AT(line, 1)));
			if (!src)
				goto broken;
			struct csonpath *dst = csonpath_new(CSONPATH_GET_STR(CSONPATH_AT(line, 2)));
			if (!dst) {
				csonpath_destroy(src);
				goto broken;
			}
			BB_TRY(bb_add_inst(bb, (struct bb_inst){.t=BB_CP, .cp={.src=src, .dst=dst}}) < 0);
		} else {
			BB_TRY(bb_add_inst(bb, (struct bb_inst){.t=BB_UNKNOW, .bb_unknow.rules_line=line }) < 0);
			CSONPATH_INREF(line);
		}
	}
	BB_TRY(bb_add_inst(bb, (struct bb_inst){.t=BB_END}) < 0);
	return 0;

broken:
	if (!bb->ilst_s) {
		bb_add_inst(bb, (struct bb_inst){.t=BB_BROKEN});
	} else {
		bb_destroy_inst(bb->ilst);
		bb->ilst[0] = (struct bb_inst){.t=BB_BROKEN};
	}
	return -1;
}

static int bb_run_(struct better_bee *bb, CSONPATH_JSON in, CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	if (CSONPATH_IS_NULL(out))
		out = in;

	struct bb_inst *ist = bb->ilst;

	if (ist->t == BB_BROKEN) {
		return -1;
	}

	for (; ist->t != BB_END; ++ist) {
		switch (ist->t) {
		case BB_CP:
		{
			if (extra_roots) {
				ist->cp.src->extra_roots = extra_roots;
				ist->cp.dst->extra_roots = extra_roots;
			}
			CSONPATH_JSON r = csonpath_find_first(ist->cp.src, in);
			if (!CSONPATH_IS_NULL(r))
				csonpath_update_or_create(ist->cp.dst, out, r);
			if (extra_roots) { /* reset to NULL */
				ist->cp.src->extra_roots = NULL;
				ist->cp.dst->extra_roots = NULL;
			}
			break;
		}
		case BB_UNKNOW:
			if (bb->unknow_callback)
				bb->unknow_callback(bb, ist->bb_unknow.rules_line,
						    in, out, extra_roots);
		}
	}
	return 0;
}


static inline void bb_destroy(struct better_bee *bb)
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
