#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "csonpath_yyjson_const.h"

const char *json_str = "{\"a\":\"x\",\"b\":{\"B\":\"y\"},\"array\":[0,\"ah\",\"oh\"],\"items\":[{\"name\":\"A\",\"price\":10},{\"name\":\"B\",\"price\":50}],\"key\":\"a\",\"threshold\":20}";

int main(void)
{
	yyjson_doc *doc = yyjson_read(json_str, strlen(json_str), 0);
	yyjson_val *root = yyjson_doc_get_root(doc);
	yyjson_val *v;
	struct find_all_ret *r;
	struct csonpath *p = csonpath_new("$.a");

	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "x"));

	p = csonpath_set_path(p, "$.b.B");
	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "y"));

	p = csonpath_set_path(p, "$['a']");
	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "x"));

	p = csonpath_set_path(p, "$.array[1]");
	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "ah"));

	p = csonpath_set_path(p, "$.array[*]");
	r = csonpath_find_all(p, root);
	assert(r->i == 3);
	free_find_all(r);

	p = csonpath_set_path(p, "$..name");
	r = csonpath_find_all(p, root);
	assert(r->i == 2);
	free_find_all(r);

	p = csonpath_set_path(p, "$.z|$.a");
	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "x"));

	p = csonpath_set_path(p, "$['a','b']");
	r = csonpath_find_all(p, root);
	assert(r->i == 2);
	free_find_all(r);

	p = csonpath_set_path(p, "$.items[?price>20]");
	r = csonpath_find_all(p, root);
	assert(r->i == 1);
	free_find_all(r);

	p = csonpath_set_path(p, "$.items[?name=\"A\"]");
	v = csonpath_find_first(p, root);
	assert(v && yyjson_get_type(v) == YYJSON_TYPE_OBJ);

	p = csonpath_set_path(p, "$.items[?name=~\"A.*\"]");
	r = csonpath_find_all(p, root);
	assert(r->i == 1);
	free_find_all(r);

	p = csonpath_set_path(p, "$.items[?price>$.threshold]");
	r = csonpath_find_all(p, root);
	assert(r->i == 1);
	free_find_all(r);

	p = csonpath_set_path(p, "$[$.key]");
	v = csonpath_find_first(p, root);
	assert(v && !strcmp(yyjson_get_str(v), "x"));

	p = csonpath_set_path(p, "$.items[?(@.name)]");
	r = csonpath_find_all(p, root);
	assert(r->i == 2);
	free_find_all(r);

	p = csonpath_set_path(p, "$.array[0,1]");
	r = csonpath_find_all(p, root);
	assert(r->i == 2);
	free_find_all(r);

	/* extra root aliases: [[name, idx]], idx is the N of $N */
	{
		const char *aliases_str = "[[\"first\", 1]]";
		const char *extra_str = "[{\"B\": \"y\"}]";
		yyjson_doc *aliases_doc = yyjson_read(aliases_str,
						      strlen(aliases_str), 0);
		yyjson_doc *extra_doc = yyjson_read(extra_str,
						    strlen(extra_str), 0);
		yyjson_val *aliases = yyjson_doc_get_root(aliases_doc);
		yyjson_val *extra_roots = yyjson_doc_get_root(extra_doc);

		p = csonpath_new_ex("$first.B", 0, aliases);
		p->extra_roots = extra_roots;
		v = csonpath_find_first(p, root);
		assert(v && !strcmp(yyjson_get_str(v), "y"));
		p->extra_roots = NULL;

		yyjson_doc_free(aliases_doc);
		yyjson_doc_free(extra_doc);
	}

	csonpath_destroy(p);
	yyjson_doc_free(doc);
	return 0;
}
