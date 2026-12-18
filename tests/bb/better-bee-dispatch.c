#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "better_bee.h"

static int custom_calls;

static int on_custom(struct better_bee *bb, CSONPATH_JSON line,
		     CSONPATH_JSON in, CSONPATH_JSON out,
		     CSONPATH_JSON extra_roots)
{
	(void)bb;
	(void)in;
	(void)out;
	(void)extra_roots;
	assert(CSONPATH_IS_STR(CSONPATH_AT(line, 0)));
	assert(!strcmp(CSONPATH_GET_STR(CSONPATH_AT(line, 0)), "custom"));
	custom_calls++;
	return 0;
}

static json_object *parse(const char *s)
{
	json_object *o = json_tokener_parse(s);

	assert(o);
	return o;
}

static json_object *field(json_object *o, const char *k)
{
	json_object *v = NULL;

	assert(json_object_object_get_ex(o, k, &v));
	return v;
}

/*
 * One rule per native handler, plus an unknown one.  It is compiled twice:
 * once to inspect the label table bound at compile time, once to run it.
 */
static const char *ALL_RULES =
	"[[\"cp\", \"$.a\", \"$.b\"],"
	" [\"force-cp\", \"$.missing\", \"$.c\", \"fb\"],"
	" [\"set\", \"$.d\", 4],"
	" [\"mk-array\", \"$.e\"],"
	" [\"mk-object\", \"$.f\"],"
	" [\"rm\", \"$.z\"],"
	" [\"foreach-ref\", \"$.l[*]\", [[\"cp\", \"$2\", \"$.g[$1]\"]], \"$.g\"],"
	" [\"if-type\", \"$.a\", \"integer\", [[\"set\", \"$.i\", true]], []],"
	" [\"if-empty\", \"$.e\", [[\"set\", \"$.j\", 1]], []],"
	" [\"bb_script\", \"$.items[*]\","
	"   [[\"mk-object\", \"$[$2]\"], [\"cp\", \"$1\", \"$[$2].v\"]]],"
	" [\"custom\", \"x\"]]";

/*
 * bb_compile must bind every instruction to its handler before any run:
 * ->tp is written by bb_add_inst from bb->labels[], not lazily in bb_run_.
 */
static void test_labels_bound_at_compile(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse(ALL_RULES);
	int seen[BB_FAIL + 1] = {0};

	assert(bb_compile(&bb, rules) == 0);
	assert(bb.relocated == 1);
	assert(bb.ilst_l > 0);

	for (size_t i = 0; i < bb.ilst_l; ++i) {
		assert(bb.ilst[i].tp != NULL);
		assert(bb.ilst[i].tp == bb.labels[bb.ilst[i].t]);
		seen[bb.ilst[i].t] = 1;
	}

	/* every runtime handler appears in this program (BB_FAIL and
	 * BB_BROKEN have their own tests) */
	assert(seen[BB_CP]);
	assert(seen[BB_FOREACH_REF]);
	assert(seen[BB_IF_TYPE]);
	assert(seen[BB_IF_EMPTY]);
	assert(seen[BB_END]);
	assert(seen[BB_UNKNOW]);
	assert(seen[BB_MK_ARRAY]);
	assert(seen[BB_MK_OBJECT]);
	assert(seen[BB_RM]);
	assert(seen[BB_SET]);
	assert(seen[BB_SCRIPT]);

	json_object_put(rules);
}

/*
 * The table maps enum -> handler.  Generated extra tokens (listify,
 * unlistify) have no handler of their own: they compile to BB_SCRIPT and
 * must never reach the instruction stream.
 */
static void test_label_table_shape(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", \"$.b\"]]");

	assert(bb_compile(&bb, rules) == 0);

	for (int t = BB_BROKEN; t <= BB_FAIL; ++t) {
		if (t == BB_listify || t == BB_unlistify)
			assert(bb.labels[t] == NULL);
		else
			assert(bb.labels[t] != NULL);
	}

	for (size_t i = 0; i < bb.ilst_l; ++i) {
		assert(bb.ilst[i].t != BB_listify);
		assert(bb.ilst[i].t != BB_unlistify);
	}

	json_object_put(rules);
}

/* A sub-program is a full better_bee and is bound by its own bb_compile. */
static void test_nested_program_bound(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse(
		"[[\"bb_script\", \"$.x\", [[\"cp\", \"$.a\", \"$.b\"]]],"
		" [\"listify\", \"$.y\"]]");
	struct better_bee *sub;

	assert(bb_compile(&bb, rules) == 0);

	assert(bb.ilst[0].t == BB_SCRIPT);
	sub = bb.ilst[0].csonpath_bb.sub;
	assert(sub);
	assert(sub->relocated == 1);
	for (size_t i = 0; i < sub->ilst_l; ++i) {
		assert(sub->ilst[i].tp != NULL);
		assert(sub->ilst[i].tp == sub->labels[sub->ilst[i].t]);
	}

	/* the generated `listify` token also compiles to a bound BB_SCRIPT */
	assert(bb.ilst[1].t == BB_SCRIPT);
	sub = bb.ilst[1].csonpath_bb.sub;
	assert(sub);
	assert(sub->relocated == 1);

	json_object_put(rules);
}

static void test_all_tokens_execute(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse(ALL_RULES);
	json_object *in = parse(
		"{\"a\":1,\"l\":[10,20],\"items\":[7,8]}");
	json_object *items, *g;

	custom_calls = 0;
	assert(bb_compile(&bb, rules) == 0);
	bb.unknow_callback = on_custom;
	assert(bb_run(&bb, in, NULL, NULL) == 0);

	assert(json_object_get_int(field(in, "b")) == 1);
	assert(!strcmp(json_object_get_string(field(in, "c")), "fb"));
	assert(json_object_get_int(field(in, "d")) == 4);
	assert(CSONPATH_IS_ARRAY(field(in, "e")));
	assert(json_object_array_length(field(in, "e")) == 0);
	assert(CSONPATH_IS_OBJ(field(in, "f")));
	assert(json_object_object_length(field(in, "f")) == 0);

	g = field(in, "g");
	assert(json_object_array_length(g) == 2);
	assert(json_object_get_int(json_object_array_get_idx(g, 0)) == 10);
	assert(json_object_get_int(json_object_array_get_idx(g, 1)) == 20);

	assert(json_object_get_boolean(field(in, "i")) == 1);
	assert(json_object_get_int(field(in, "j")) == 1);

	items = field(in, "items");
	assert(json_object_array_length(items) == 2);
	assert(json_object_get_int(
		field(json_object_array_get_idx(items, 0), "v")) == 7);
	assert(json_object_get_int(
		field(json_object_array_get_idx(items, 1), "v")) == 8);

	/* the unknown rule reached the callback exactly once */
	assert(custom_calls == 1);

	json_object_put(rules);
	json_object_put(in);
}

/* bb_destroy resets the binding, so the same struct can compile again. */
static void test_destroy_resets_and_recompile(void)
{
	struct better_bee bb = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", \"$.b\"]]");
	json_object *in = parse("{\"a\":1}");
	json_object *rules2 = parse("[[\"set\", \"$.c\", 2]]");
	json_object *in2 = parse("{}");

	assert(bb_compile(&bb, rules) == 0);
	assert(bb_run(&bb, in, NULL, NULL) == 0);
	assert(json_object_get_int(field(in, "b")) == 1);

	bb_destroy(&bb);
	assert(bb.relocated == 0);
	assert(bb.ilst == NULL);
	assert(bb.labels[BB_CP] == NULL);

	assert(bb_compile(&bb, rules2) == 0);
	assert(bb.relocated == 1);
	assert(bb.ilst[0].t == BB_SET);
	assert(bb.ilst[0].tp == bb.labels[BB_SET]);
	assert(bb_run(&bb, in2, NULL, NULL) == 0);
	assert(json_object_get_int(field(in2, "c")) == 2);

	bb_destroy(&bb);
	json_object_put(rules);
	json_object_put(rules2);
	json_object_put(in);
	json_object_put(in2);
}

/* BB_FAIL is a terminal handler: it reports and stops. */
static void test_fail_token(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"fail\", \"boom\"]]");
	json_object *in = parse("{}");

	assert(bb_compile(&bb, rules) == 0);
	assert(bb.ilst[0].t == BB_FAIL);
	assert(bb.ilst[0].tp == bb.labels[BB_FAIL]);
	assert(bb_run(&bb, in, NULL, NULL) == -1);
	assert(!strcmp(bb_error(&bb), "boom"));

	json_object_put(rules);
	json_object_put(in);
}

/* A failed compile keeps the sentinel; bb_run must never dispatch on it. */
static void test_broken_program(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"cp\", \"$.[\", \"$.b\"]]");
	json_object *in = parse("{}");

	assert(bb_compile(&bb, rules) < 0);
	assert(bb.ilst[0].t == BB_BROKEN);
	assert(bb_run(&bb, in, NULL, NULL) == -1);
	assert(bb_run(&bb, in, NULL, NULL) == -1);

	json_object_put(rules);
	json_object_put(in);
}

int main(void)
{
	test_labels_bound_at_compile();
	test_label_table_shape();
	test_nested_program_bound();
	test_all_tokens_execute();
	test_destroy_resets_and_recompile();
	test_fail_token();
	test_broken_program();
	return 0;
}
