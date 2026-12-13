#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "csonpath_better_deal.h"

static int fallback_calls;

static int fallback(struct cbd *nope, CSONPATH_JSON line,
		    CSONPATH_JSON in, CSONPATH_JSON out,
		    CSONPATH_JSON extra_roots)
{
	(void)nope;
	(void)line;
	(void)in;
	(void)out;
	(void)extra_roots;
	fallback_calls++;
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

static int has(json_object *o, const char *k)
{
	json_object *v = NULL;
	return json_object_object_get_ex(o, k, &v);
}

/*
 * rm on the json-c backend: object members are deleted, array slots are set
 * to JSON null and nothing is shifted (json_object_array_put_idx(idx, NULL)).
 * The Python backend compacts instead; tests/cbd/test_csonpath_better_deal.py pins that
 * side of the contract.
 */

/* rm is a native handler: it must not fall back to the unknown callback. */
static void test_rm_object(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"rm\", \"$.a.b\"],"
		" [\"rm\", \"$.missing\"],"
		" [\"rm\", \"$\"]]");
	json_object *in = parse("{\"a\":{\"b\":1,\"keep\":2},\"top\":3}");

	fallback_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd.ilst[0].t == CBD_RM);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_RM]);
	cbd.unknow_callback = fallback;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	assert(fallback_calls == 0);
	assert(!has(field(in, "a"), "b"));
	assert(json_object_get_int(field(field(in, "a"), "keep")) == 2);
	assert(json_object_get_int(field(in, "top")) == 3);

	json_object_put(rules);
	json_object_put(in);
}

static void test_rm_array_leaves_hole(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\", \"$.items[1]\"]]");
	json_object *in = parse("{\"items\":[\"a\",\"b\",\"c\"]}");
	json_object *items;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	items = field(in, "items");
	assert(json_object_array_length(items) == 3);
	assert(!strcmp(json_object_get_string(json_object_array_get_idx(items, 0)),
		       "a"));
	assert(json_object_is_type(json_object_array_get_idx(items, 1),
				   json_type_null));
	assert(!strcmp(json_object_get_string(json_object_array_get_idx(items, 2)),
		       "c"));

	json_object_put(rules);
	json_object_put(in);
}

static void test_rm_wildcard_leaves_holes(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\", \"$.items[*]\"]]");
	json_object *in = parse("{\"items\":[1,2,3]}");
	json_object *items;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	items = field(in, "items");
	assert(json_object_array_length(items) == 3);
	for (size_t i = 0; i < 3; ++i)
		assert(json_object_is_type(json_object_array_get_idx(items, i),
					   json_type_null));

	json_object_put(rules);
	json_object_put(in);
}

/*
 * json-c does not shift array slots, so the filter walk keeps its indexes:
 * both matches become null holes and the trailing element stays in place.
 */
static void test_rm_filter_leaves_holes(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\", \"$.users[?type == \\\"a\\\"]\"]]");
	json_object *in = parse(
		"{\"users\":[{\"type\":\"a\",\"n\":1},"
		"           {\"type\":\"a\",\"n\":2},"
		"           {\"type\":\"b\",\"n\":3}]}");
	json_object *users;

	fallback_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	cbd.unknow_callback = fallback;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	assert(fallback_calls == 0);
	users = field(in, "users");
	assert(json_object_array_length(users) == 3);
	assert(json_object_is_type(json_object_array_get_idx(users, 0),
				   json_type_null));
	assert(json_object_is_type(json_object_array_get_idx(users, 1),
				   json_type_null));
	assert(!strcmp(json_object_get_string(
		field(json_object_array_get_idx(users, 2), "type")), "b"));
	assert(json_object_get_int(
		field(json_object_array_get_idx(users, 2), "n")) == 3);

	json_object_put(rules);
	json_object_put(in);
}

/* rm keeps working through the $2 extra root exposed by foreach-ref. */
static void test_rm_extra_roots(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"foreach-ref\", \"$.items[*]\","
		"   [[\"rm\", \"$2.drop\"]]]]");
	json_object *in = parse(
		"{\"items\":[{\"drop\":1,\"keep\":2},{\"drop\":3,\"keep\":4}]}");
	json_object *items;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	items = field(in, "items");
	assert(json_object_array_length(items) == 2);
	for (size_t i = 0; i < 2; ++i) {
		json_object *el = json_object_array_get_idx(items, i);

		assert(!has(el, "drop"));
		assert(json_object_get_int(field(el, "keep")) == (int)(2 + 2 * i));
	}

	json_object_put(rules);
	json_object_put(in);
}

static void test_rm_separate_output(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\", \"$.a\"]]");
	json_object *in = parse("{\"a\":1}");
	json_object *out = parse("{}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, out, NULL) == -1);
	assert(cbd.err == CBD_ERUN);
	assert(cbd.errmsg);
	assert(strstr(cbd.errmsg, "separate output"));

	/* in-place deletion did not happen; the separate output is untouched */
	assert(json_object_get_int(field(in, "a")) == 1);
	assert(!has(out, "a"));

	json_object_put(rules);
	json_object_put(in);
	json_object_put(out);
}

static void test_rm_invalid_path(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\", 42]]");

	/* json-c would stringify 42 without CBD_GET_STR_STRICT */
	assert(cbd_compile(&cbd, rules) == -1);
	assert(cbd.err == CBD_ERULES);
	assert(cbd.errmsg);
	assert(strstr(cbd.errmsg, "path must be a string"));

	json_object_put(rules);
}

static void test_rm_missing_path(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"rm\"]]");

	assert(cbd_compile(&cbd, rules) == -1);
	assert(cbd.err == CBD_ERULES);
	assert(cbd.errmsg);
	assert(strstr(cbd.errmsg, "path must be a string"));

	json_object_put(rules);
}

int main(void)
{
	test_rm_object();
	test_rm_array_leaves_hole();
	test_rm_wildcard_leaves_holes();
	test_rm_filter_leaves_holes();
	test_rm_extra_roots();
	test_rm_separate_output();
	test_rm_invalid_path();
	test_rm_missing_path();
	return 0;
}
