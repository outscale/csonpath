use std::ffi::{c_char, c_int, c_void};

#[repr(C)]
pub struct Csonpath {
    pub compile_error: *const c_char,
    pub flags: c_int,
    pub extra_roots: *mut c_void,
    pub root_aliases: *mut c_void,
    pub backend_ctx: *mut c_void,
    pub regex_cnt: c_int,
    pub regexs: *mut c_void,
    /* The C struct has a flexible array member `char data[]` here.
     * Rust never allocates this struct or indexes into `data`, so it is
     * intentionally omitted. */
}

#[repr(C)]
pub union CsonpathChildInfoData {
    pub idx: c_int,
    pub key: *const c_char,
}

#[repr(C)]
pub struct CsonpathChildInfo {
    pub type_: c_int,
    pub data: CsonpathChildInfoData,
}

extern "C" {
    pub fn csonpath_new(path: *const c_char) -> *mut Csonpath;
    pub fn csonpath_new_ex(path: *const c_char, flags: c_int, root_aliases: *mut c_void) -> *mut Csonpath;
    pub fn csonpath_set_path(cp: *mut Csonpath, path: *const c_char) -> *mut Csonpath;
    pub fn csonpath_destroy(cp: *mut Csonpath);
    pub fn csonpath_find_first(cp: *mut Csonpath, origin: *mut c_void) -> *mut c_void;
    pub fn csonpath_find_all(cp: *mut Csonpath, origin: *mut c_void) -> *mut c_void;
    pub fn csonpath_remove(cp: *mut Csonpath, origin: *mut c_void) -> c_int;
    pub fn csonpath_update_or_create(
        cp: *mut Csonpath,
        origin: *mut c_void,
        new_val: *mut c_void,
    ) -> c_int;
    pub fn csonpath_callback(
        cp: *mut Csonpath,
        origin: *mut c_void,
        callback: *mut c_void,
        udata: *mut c_void,
    ) -> c_int;
    pub fn csonpath_update_or_create_callback(
        cp: *mut Csonpath,
        origin: *mut c_void,
        callback: *mut c_void,
        udata: *mut c_void,
    ) -> c_int;
}

pub type CbdCallbackFn = extern "C" fn(
    udata: *mut c_void,
    line: *mut c_void,
    input: *mut c_void,
    output: *mut c_void,
    extra_roots: *mut c_void,
) -> c_int;

extern "C" {
    pub fn cbd_rs_new(rules: *mut c_void) -> *mut c_void;
    pub fn cbd_rs_errno(handle: *mut c_void) -> c_int;
    pub fn cbd_rs_error(handle: *mut c_void) -> *const c_char;
    pub fn cbd_rs_run(
        handle: *mut c_void,
        input: *mut c_void,
        output: *mut c_void,
        extra_roots: *mut c_void,
    ) -> c_int;
    pub fn cbd_rs_set_callback(
        handle: *mut c_void,
        cb: Option<CbdCallbackFn>,
        udata: *mut c_void,
    );
    pub fn cbd_rs_destroy(handle: *mut c_void);
}
