enum {
	CBD_BROKEN,
	CBD_CP,
	CBD_END,
	CBD_UNKNOW
};

struct cbd_cpinfo {
	struct csonpath *src;
	struct csonpath *dst;
};

struct cbd_inst {
	int t;
	union {
		struct cbd_cpinfo cp;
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
		csonpath_destroy(ist->cp.src);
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

static int cbd_compile(struct cbd *cbd, CSONPATH_JSON in)
{
	CSONPATH_JSON line;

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
			CBD_TRY(cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_CP, .cp={.src=src, .dst=dst}}) < 0);
		} else {
			CBD_TRY(cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_UNKNOW, .cbd_unknow.rules_line=line }) < 0);
			CSONPATH_INREF(line);
		}
	}
	CBD_TRY(cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_END}) < 0);
	return 0;

broken:
	if (!cbd->ilst_s) {
		cbd_add_inst(cbd, (struct cbd_inst){.t=CBD_BROKEN});
	} else {
		cbd_destroy_inst(cbd->ilst);
		cbd->ilst[0] = (struct cbd_inst){.t=CBD_BROKEN};
	}
	return -1;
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
		case CBD_UNKNOW:
			if (cbd->unknow_callback)
				cbd->unknow_callback(cbd, ist->cbd_unknow.rules_line,
						    in, out, extra_roots);
		}
	}
	return 0;
}


static inline void cbd_destroy(struct cbd *cbd)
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
