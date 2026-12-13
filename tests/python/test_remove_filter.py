import csonpath

# `csonpath_remove` through a filter used to segfault: the remove block
# declared need_reloop_in but the filter branch never armed it, so the
# loop kept iterating over the container it had just mutated (and the
# next element had shifted into the removed index).  Removing a field
# inside the matched element must keep working and must not touch the
# outer array.


def test_remove_nested_filter_removes_every_match():
    data = {"items": [{"v": 1}, {"v": 1}, {"v": 2}]}
    cp = csonpath.CsonPath('$.items[?v == 1]')

    assert cp.remove(data) == 2
    assert data == {"items": [{"v": 2}]}


def test_remove_root_filter_removes_every_match():
    data = [{"v": 1}, {"v": 1}, {"v": 2}]
    cp = csonpath.CsonPath('$[?v == 1]')

    assert cp.remove(data) == 2
    assert data == [{"v": 2}]


def test_remove_non_consecutive_filter_matches():
    data = {"items": [{"v": 1}, {"v": 5}, {"v": 1}]}
    cp = csonpath.CsonPath('$.items[?v == 1]')

    assert cp.remove(data) == 2
    assert data == {"items": [{"v": 5}]}


def test_remove_field_under_filter_keeps_array_untouched():
    data = {"items": [{"v": 1, "drop": True}, {"v": 2, "drop": True}]}
    cp = csonpath.CsonPath('$.items[?v == 1].drop')

    assert cp.remove(data) == 1
    assert data == {"items": [{"v": 1}, {"v": 2, "drop": True}]}
