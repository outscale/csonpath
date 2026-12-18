#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "better_bee.h"

static json_object *parse(const char *s)
{
	json_object *o = json_tokener_parse(s);
	assert(o);
	return o;
}

static int fail_callback(struct better_bee *bb, CSONPATH_JSON line,
			 CSONPATH_JSON in, CSONPATH_JSON out,
			 CSONPATH_JSON extra_roots)
{
	(void)bb;
	(void)line;
	(void)in;
	(void)out;
	(void)extra_roots;
	return -1;
}

static void test_compile_bad_path(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"cp\", \"$.[\", \"$.b\"]]");

	assert(bb_compile(&bb, rules) < 0);
	assert(bb.err == BB_EPATH);
	assert(strstr(bb_error(&bb), "unclose union") != NULL);

	json_object_put(rules);
}

static void test_compile_rules_must_be_array(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("{\"not\": \"an array\"}");

	assert(bb_compile(&bb, rules) < 0);
	assert(bb.err == BB_ERULES);
	assert(strstr(bb_error(&bb), "rules must be an array") != NULL);

	json_object_put(rules);
}

static void test_compile_empty_cp_sources(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"cp\", [], \"$.b\"]]");

	assert(bb_compile(&bb, rules) < 0);
	assert(bb.err == BB_ERULES);
	assert(strstr(bb_error(&bb), "source list is empty") != NULL);

	json_object_put(rules);
}

static void test_compile_set_missing_value(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"set\", \"$.a\"]]");

	assert(bb_compile(&bb, rules) < 0);
	assert(bb.err == BB_ERULES);
	assert(strstr(bb_error(&bb), "set needs a value") != NULL);

	json_object_put(rules);
}

static void test_run_callback_failure(void)
{
	BB_AUTO_DEINIT struct better_bee bb = {0};
	json_object *rules = parse("[[\"mark\", \"$.a\", 1]]");
	json_object *in = parse("{}");

	assert(bb_compile(&bb, rules) == 0);
	assert(bb.err == BB_EOK);
	assert(!strcmp(bb_error(&bb), ""));

	bb.unknow_callback = fail_callback;
	assert(bb_run(&bb, in, NULL, NULL) < 0);
	assert(bb.err == BB_ECALLBACK);
	assert(!strcmp(bb_error(&bb), "callback failed"));

	json_object_put(rules);
	json_object_put(in);
}

int main(void)
{
	test_compile_bad_path();
	test_compile_rules_must_be_array();
	test_compile_empty_cp_sources();
	test_compile_set_missing_value();
	test_run_callback_failure();
	return 0;
}
