#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "csonpath_better_deal.h"

static int custom_calls;

static int on_custom(struct cbd *cbd, CSONPATH_JSON line,
		     CSONPATH_JSON in, CSONPATH_JSON out,
		     CSONPATH_JSON extra_roots)
{
	(void)cbd;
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
	" [\"cbd_script\", \"$.items[*]\","
	"   [[\"mk-object\", \"$[$2]\"], [\"cp\", \"$1\", \"$[$2].v\"]]],"
	" [\"custom\", \"x\"]]";

/*
 * cbd_compile must bind every instruction to its handler before any run:
 * ->tp is written by cbd_add_inst from cbd->labels[], not lazily in cbd_run_.
 */
static void test_labels_bound_at_compile(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(ALL_RULES);
	int seen[CBD_FAIL + 1] = {0};

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd.relocated == 1);
	assert(cbd.ilst_l > 0);

	for (size_t i = 0; i < cbd.ilst_l; ++i) {
		assert(cbd.ilst[i].tp != NULL);
		assert(cbd.ilst[i].tp == cbd.labels[cbd.ilst[i].t]);
		seen[cbd.ilst[i].t] = 1;
	}

	/* every runtime handler appears in this program (CBD_FAIL and
	 * CBD_BROKEN have their own tests) */
	assert(seen[CBD_CP]);
	assert(seen[CBD_FOREACH_REF]);
	assert(seen[CBD_IF_TYPE]);
	assert(seen[CBD_IF_EMPTY]);
	assert(seen[CBD_END]);
	assert(seen[CBD_UNKNOW]);
	assert(seen[CBD_MK_ARRAY]);
	assert(seen[CBD_MK_OBJECT]);
	assert(seen[CBD_RM]);
	assert(seen[CBD_SET]);
	assert(seen[CBD_SCRIPT]);

	json_object_put(rules);
}

/*
 * The table maps enum -> handler.  Generated extra tokens (listify,
 * unlistify) have no handler of their own: they compile to CBD_SCRIPT and
 * must never reach the instruction stream.
 */
static void test_label_table_shape(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", \"$.b\"]]");

	assert(cbd_compile(&cbd, rules) == 0);

	for (int t = CBD_BROKEN; t <= CBD_FAIL; ++t) {
		if (t == CBD_listify || t == CBD_unlistify)
			assert(cbd.labels[t] == NULL);
		else
			assert(cbd.labels[t] != NULL);
	}

	for (size_t i = 0; i < cbd.ilst_l; ++i) {
		assert(cbd.ilst[i].t != CBD_listify);
		assert(cbd.ilst[i].t != CBD_unlistify);
	}

	json_object_put(rules);
}

/* A sub-program is a full csonpath_better_deal and is bound by its own cbd_compile. */
static void test_nested_program_bound(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cbd_script\", \"$.x\", [[\"cp\", \"$.a\", \"$.b\"]]],"
		" [\"listify\", \"$.y\"]]");
	struct cbd *sub;

	assert(cbd_compile(&cbd, rules) == 0);

	assert(cbd.ilst[0].t == CBD_SCRIPT);
	sub = cbd.ilst[0].csonpath_cbd.sub;
	assert(sub);
	assert(sub->relocated == 1);
	for (size_t i = 0; i < sub->ilst_l; ++i) {
		assert(sub->ilst[i].tp != NULL);
		assert(sub->ilst[i].tp == sub->labels[sub->ilst[i].t]);
	}

	/* the generated `listify` token also compiles to a bound CBD_SCRIPT */
	assert(cbd.ilst[1].t == CBD_SCRIPT);
	sub = cbd.ilst[1].csonpath_cbd.sub;
	assert(sub);
	assert(sub->relocated == 1);

	json_object_put(rules);
}

static void test_all_tokens_execute(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(ALL_RULES);
	json_object *in = parse(
		"{\"a\":1,\"l\":[10,20],\"items\":[7,8]}");
	json_object *items, *g;

	custom_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	cbd.unknow_callback = on_custom;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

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

/* cbd_destroy resets the binding, so the same struct can compile again. */
static void test_destroy_resets_and_recompile(void)
{
	struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", \"$.b\"]]");
	json_object *in = parse("{\"a\":1}");
	json_object *rules2 = parse("[[\"set\", \"$.c\", 2]]");
	json_object *in2 = parse("{}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);
	assert(json_object_get_int(field(in, "b")) == 1);

	cbd_destroy(&cbd);
	assert(cbd.relocated == 0);
	assert(cbd.ilst == NULL);
	assert(cbd.labels[CBD_CP] == NULL);

	assert(cbd_compile(&cbd, rules2) == 0);
	assert(cbd.relocated == 1);
	assert(cbd.ilst[0].t == CBD_SET);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_SET]);
	assert(cbd_run(&cbd, in2, NULL, NULL) == 0);
	assert(json_object_get_int(field(in2, "c")) == 2);

	cbd_destroy(&cbd);
	json_object_put(rules);
	json_object_put(rules2);
	json_object_put(in);
	json_object_put(in2);
}

/* CBD_FAIL is a terminal handler: it reports and stops. */
static void test_fail_token(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"fail\", \"boom\"]]");
	json_object *in = parse("{}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd.ilst[0].t == CBD_FAIL);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_FAIL]);
	assert(cbd_run(&cbd, in, NULL, NULL) == -1);
	assert(!strcmp(cbd_error(&cbd), "boom"));

	json_object_put(rules);
	json_object_put(in);
}

static void test_cbd_script_aliases(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cbd_script\", \"$.items[*]\","
		"   [[\"mk-object\", \"$[$key]\"],"
		"    [\"cp\", \"$value\", \"$[$key].v\"],"
		"    [\"cp\", \"$3\", \"$[$key].ctx\"]]]]");
	json_object *in = parse("{\"items\":[1,2]}");
	json_object *roots = json_object_new_array();
	json_object *items;
	json_object *first;

	assert(roots);
	json_object_array_add(roots, json_object_new_string("outer"));

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, roots) == 0);

	items = field(in, "items");
	assert(json_object_array_length(items) == 2);
	first = json_object_array_get_idx(items, 0);
	assert(json_object_get_int(field(first, "v")) == 1);
	assert(!strcmp(json_object_get_string(field(first, "ctx")), "outer"));
	assert(json_object_get_int(field(json_object_array_get_idx(items, 1), "v")) == 2);

	json_object_put(roots);
	json_object_put(rules);
	json_object_put(in);
}

/* A failed compile keeps the sentinel; cbd_run must never dispatch on it. */
static void test_broken_program(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.[\", \"$.b\"]]");
	json_object *in = parse("{}");

	assert(cbd_compile(&cbd, rules) < 0);
	assert(cbd.ilst[0].t == CBD_BROKEN);
	assert(cbd_run(&cbd, in, NULL, NULL) == -1);
	assert(cbd_run(&cbd, in, NULL, NULL) == -1);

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
	test_cbd_script_aliases();
	test_broken_program();
	return 0;
}
