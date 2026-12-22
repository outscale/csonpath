pub mod error;
pub mod error_capture;
pub mod ffi;
pub mod backend_serde;

pub use error_capture::{clear_last_error, last_error};

use std::ffi::{c_int, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use ffi::*;
use serde_json::Value;
use error::CsonpathError;

pub use ffi::CsonpathChildInfo;

pub const CSONPATH_CHILD_NONE: c_int = 0;
pub const CSONPATH_CHILD_INTEGER: c_int = 1;
pub const CSONPATH_CHILD_STR: c_int = 2;

pub const CSONPATH_AUTO_ROOT: c_int = 1;
pub const CSONPATH_NO_DESTROY: c_int = 1 << 1;
pub const CSONPATH_RETURN_EMPTY_ARRAY: c_int = 1 << 2;

/* csonpathBetterDeal error kinds (enum cbd_err in csonpath_better_deal.h). */
pub const CBD_EOK: c_int = 0;
pub const CBD_ENOMEM: c_int = 1;
pub const CBD_ERULES: c_int = 2;
pub const CBD_EPATH: c_int = 3;
pub const CBD_ERUN: c_int = 4;
pub const CBD_ECALLBACK: c_int = 5;

impl CsonpathChildInfo {
    pub fn is_none(&self) -> bool {
        self.type_ == CSONPATH_CHILD_NONE
    }

    pub fn is_integer(&self) -> bool {
        self.type_ == CSONPATH_CHILD_INTEGER
    }

    pub fn is_string(&self) -> bool {
        self.type_ == CSONPATH_CHILD_STR
    }

    pub fn idx(&self) -> Option<usize> {
        if self.is_integer() {
            Some(unsafe { self.data.idx } as usize)
        } else {
            None
        }
    }

    pub fn key(&self) -> Option<&str> {
        if self.is_string() {
            unsafe {
                let c = CStr::from_ptr(self.data.key);
                Some(std::str::from_utf8_unchecked(c.to_bytes()))
            }
        } else {
            None
        }
    }
}

pub struct CallbackContext<'a> {
    pub parent: *const Value,
    pub child_info: &'a CsonpathChildInfo,
    pub current: &'a mut Value,
}

impl<'a> CallbackContext<'a> {
    pub fn parent_ref(&self) -> Option<&Value> {
        if self.parent == self.current as *const Value {
            None
        } else {
            unsafe { Some(&*self.parent) }
        }
    }
}

struct TrampolineData<'a> {
    f: &'a mut dyn FnMut(CallbackContext) -> Result<(), CsonpathError>,
    error: &'a mut Option<CsonpathError>,
}

extern "C" fn callback_trampoline(
    parent: *mut Value,
    ci: *mut c_void,
    current: *mut Value,
    udata: *mut c_void,
) -> c_int {
    unsafe {
        let data = &mut *(udata as *mut TrampolineData<'_>);
        let context = CallbackContext {
            parent: parent as *const Value,
            child_info: &*(ci as *const CsonpathChildInfo),
            current: &mut *current,
        };
        match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| (data.f)(context))) {
            Ok(Ok(())) => 0,
            Ok(Err(e)) => {
                *data.error = Some(e);
                -1
            }
            Err(_) => -1,
        }
    }
}

pub struct CsonPath {
    raw: *mut Csonpath,
    extra_roots: Option<Box<Value>>,
}

impl CsonPath {
    pub fn from_raw(raw: *mut Csonpath) -> Self {
        CsonPath { raw, extra_roots: None }
    }

    pub fn raw_ptr(&self) -> *mut Csonpath {
        self.raw
    }

    pub fn new(path: &str) -> Result<Self, CsonpathError> {
        Self::new_with_flags(path, 0)
    }

    pub fn new_with_flags(path: &str, flags: i32) -> Result<Self, CsonpathError> {
        let cp = Self::new_lenient_with_flags(path, flags);
        if let Some(err) = cp.compile_error() {
            return Err(CsonpathError::CompileError(err));
        }
        Ok(cp)
    }

    pub fn new_lenient(path: &str) -> Self {
        Self::new_lenient_with_flags(path, 0)
    }

    pub fn new_lenient_with_flags(path: &str, flags: i32) -> Self {
        let c_path = CString::new(path).unwrap_or_else(|_| CString::new("").unwrap());
        let raw = unsafe {
            csonpath_new_ex(c_path.as_ptr(), flags | CSONPATH_NO_DESTROY, std::ptr::null_mut())
        };
        CsonPath { raw, extra_roots: None }
    }

    pub fn compile_error(&self) -> Option<String> {
        unsafe {
            let ce = (*self.raw).compile_error;
            if ce.is_null() {
                None
            } else {
                Some(std::ffi::CStr::from_ptr(ce).to_string_lossy().into_owned())
            }
        }
    }

    pub fn is_valid(&self) -> bool {
        self.compile_error().is_none()
    }

    pub fn set_extra_roots(&mut self, roots: Vec<Value>) {
        unsafe { (*self.raw).extra_roots = std::ptr::null_mut(); }
        self.extra_roots = None;
        let boxed = Box::new(Value::Array(roots));
        let raw_ptr = Box::into_raw(boxed);
        unsafe { (*self.raw).extra_roots = raw_ptr as *mut c_void; }
        self.extra_roots = Some(unsafe { Box::from_raw(raw_ptr) });
    }

    pub fn clear_extra_roots(&mut self) {
        unsafe { (*self.raw).extra_roots = std::ptr::null_mut(); }
        self.extra_roots = None;
    }

    pub fn builder(path: &str) -> CsonPathBuilder {
        CsonPathBuilder::new(path)
    }

    fn runtime_error_if_set(&self) -> Result<(), CsonpathError> {
        if let Some(err) = last_error() {
            Err(CsonpathError::RuntimeError(err))
        } else {
            Ok(())
        }
    }

    pub fn find_first_lenient(&self, value: &Value) -> Result<Value, CsonpathError> {
        clear_last_error();
        let raw_result = unsafe {
            csonpath_find_first(self.raw, value as *const Value as *mut c_void)
        };
        if raw_result.is_null() {
            self.runtime_error_if_set()?;
            Ok(Value::Null)
        } else {
            // raw_result points INSIDE the original tree — clone, do not free
            Ok(unsafe { (*(raw_result as *mut Value)).clone() })
        }
    }

    pub fn find_first(&self, value: &Value) -> Result<Option<Value>, CsonpathError> {
        match self.find_first_lenient(value)? {
            Value::Null => Ok(None),
            v => Ok(Some(v)),
        }
    }

    pub fn set_return_empty_array(&mut self, value: bool) {
        unsafe {
            if value {
                (*self.raw).flags |= CSONPATH_RETURN_EMPTY_ARRAY;
            } else {
                (*self.raw).flags &= !CSONPATH_RETURN_EMPTY_ARRAY;
            }
        }
    }

    pub fn find_all_lenient(&self, value: &Value) -> Result<Value, CsonpathError> {
        clear_last_error();
        let raw_result = unsafe {
            csonpath_find_all(self.raw, value as *const Value as *mut c_void)
        };
        if raw_result.is_null() {
            self.runtime_error_if_set()?;
            return Ok(Value::Null);
        }
        unsafe { Ok(*Box::from_raw(raw_result as *mut Value)) }
    }

    pub fn find_all(&self, value: &Value) -> Result<Option<Value>, CsonpathError> {
        match self.find_all_lenient(value)? {
            Value::Null => Ok(None),
            v => Ok(Some(v)),
        }
    }

    pub fn remove(&self, value: &mut Value) -> Result<usize, CsonpathError> {
        clear_last_error();
        let count = unsafe {
            csonpath_remove(self.raw, value as *mut Value as *mut c_void)
        };
        if count >= 0 {
            Ok(count as usize)
        } else {
            self.runtime_error_if_set()?;
            Err(CsonpathError::CompileError("remove failed".into()))
        }
    }

    pub fn update_or_create(&self, value: &mut Value, new_val: Value) -> Result<usize, CsonpathError> {
        let new_ptr = Box::into_raw(Box::new(new_val));
        clear_last_error();
        let rc = unsafe {
            csonpath_update_or_create(
                self.raw,
                value as *mut Value as *mut c_void,
                new_ptr as *mut c_void
            )
        };
        // The C core always passes do_incref=1, so it cloned new_val.
        // We still own new_ptr and must free it.
        unsafe { let _ = Box::from_raw(new_ptr); }
        if rc >= 0 {
            Ok(rc as usize)
        } else {
            self.runtime_error_if_set()?;
            Err(CsonpathError::CompileError("update_or_create failed".into()))
        }
    }

    fn call_callback<F>(
        &self,
        value: &mut Value,
        mut f: F,
        c_fn: unsafe extern "C" fn(
            cp: *mut Csonpath,
            origin: *mut c_void,
            callback: *mut c_void,
            udata: *mut c_void,
        ) -> c_int,
    ) -> Result<usize, CsonpathError>
    where
        F: FnMut(CallbackContext) -> Result<(), CsonpathError>,
    {
        let mut error: Option<CsonpathError> = None;
        let mut trampoline_data = TrampolineData {
            f: &mut f,
            error: &mut error,
        };

        clear_last_error();
        let count = unsafe {
            c_fn(
                self.raw,
                value as *mut Value as *mut c_void,
                callback_trampoline as *mut c_void,
                &mut trampoline_data as *mut _ as *mut c_void,
            )
        };

        if let Some(e) = error {
            return Err(e);
        }
        if count >= 0 {
            Ok(count as usize)
        } else {
            self.runtime_error_if_set()?;
            Err(CsonpathError::CompileError("callback aborted".into()))
        }
    }

    pub fn callback<F>(&self, value: &mut Value, f: F) -> Result<usize, CsonpathError>
    where
        F: FnMut(CallbackContext) -> Result<(), CsonpathError>,
    {
        self.call_callback(value, f, csonpath_callback)
    }

    pub fn update_or_create_callback<F>(
        &self,
        value: &mut Value,
        f: F,
    ) -> Result<usize, CsonpathError>
    where
        F: FnMut(CallbackContext) -> Result<(), CsonpathError>,
    {
        self.call_callback(value, f, csonpath_update_or_create_callback)
    }
}

impl Drop for CsonPath {
    fn drop(&mut self) {
        // extra_roots is owned by Rust (self.extra_roots); clear the C pointer
        // before destroying so the core never touches freed memory.
        unsafe { (*self.raw).extra_roots = std::ptr::null_mut(); }
        unsafe { csonpath_destroy(self.raw); }
    }
}

pub struct CsonPathBuilder {
    path: String,
    flags: i32,
    extra_roots: Option<Vec<Value>>,
}

impl CsonPathBuilder {
    pub fn new(path: &str) -> Self {
        CsonPathBuilder {
            path: path.to_string(),
            flags: 0,
            extra_roots: None,
        }
    }

    pub fn auto_root(mut self, value: bool) -> Self {
        if value {
            self.flags |= CSONPATH_AUTO_ROOT;
        } else {
            self.flags &= !CSONPATH_AUTO_ROOT;
        }
        self
    }

    pub fn return_empty_array(mut self, value: bool) -> Self {
        if value {
            self.flags |= CSONPATH_RETURN_EMPTY_ARRAY;
        } else {
            self.flags &= !CSONPATH_RETURN_EMPTY_ARRAY;
        }
        self
    }

    pub fn extra_roots(mut self, roots: Vec<Value>) -> Self {
        self.extra_roots = Some(roots);
        self
    }

    pub fn build(mut self) -> Result<CsonPath, CsonpathError> {
        let mut cp = CsonPath::new_lenient_with_flags(&self.path, self.flags);
        if let Some(err) = cp.compile_error() {
            return Err(CsonpathError::CompileError(err));
        }
        if let Some(roots) = self.extra_roots.take() {
            cp.set_extra_roots(roots);
        }
        Ok(cp)
    }
}

/// Context passed to a csonpathBetterDeal unknown-rule callback.
///
/// `input` is a raw pointer because the program may run in place (`out`
/// aliases `in`); use [`input_ref`](Self::input_ref) to read it when it is a
/// distinct value, like `CallbackContext::parent_ref`.
pub struct CBDCallbackContext<'a> {
    pub line: &'a Value,
    input: *const Value,
    pub output: &'a mut Value,
    pub extra_roots: Option<&'a Value>,
}

impl<'a> CBDCallbackContext<'a> {
    /// `None` when `out` aliases `in` (in-place run).
    pub fn input_ref(&self) -> Option<&Value> {
        if self.input == self.output as *const Value {
            None
        } else {
            unsafe { Some(&*self.input) }
        }
    }
}

type CBDCallback =
    Box<dyn for<'a> FnMut(CBDCallbackContext<'a>) -> Result<(), CsonpathError>>;

struct CBDCallbackState {
    f: CBDCallback,
    error: Option<CsonpathError>,
}

extern "C" fn cbd_callback_trampoline(
    udata: *mut c_void,
    line: *mut c_void,
    input: *mut c_void,
    output: *mut c_void,
    extra_roots: *mut c_void,
) -> c_int {
    unsafe {
        let state = &mut *(udata as *mut CBDCallbackState);
        let context = CBDCallbackContext {
            line: &*(line as *const Value),
            input: input as *const Value,
            output: &mut *(output as *mut Value),
            extra_roots: if extra_roots.is_null() {
                None
            } else {
                Some(&*(extra_roots as *const Value))
            },
        };
        match catch_unwind(AssertUnwindSafe(|| (state.f)(context))) {
            Ok(Ok(())) => 0,
            Ok(Err(e)) => {
                state.error = Some(e);
                -1
            }
            Err(_) => -1,
        }
    }
}

fn cbd_error(raw: *mut c_void) -> CsonpathError {
    unsafe {
        let kind = cbd_rs_errno(raw);
        let message = CStr::from_ptr(cbd_rs_error(raw)).to_string_lossy().into_owned();
        match kind {
            CBD_ERULES | CBD_EPATH => CsonpathError::CompileError(message),
            _ => CsonpathError::RuntimeError(message),
        }
    }
}

/// Compiled csonpathBetterDeal program (the C port of the CDJ rule engine).
pub struct BetterDeal {
    raw: *mut c_void,
    callback: Option<Box<CBDCallbackState>>,
}

impl BetterDeal {
    pub fn new(rules: &Value) -> Result<Self, CsonpathError> {
        let cbd = Self::new_lenient(rules);
        if let Some(err) = cbd.compile_error() {
            return Err(err);
        }
        Ok(cbd)
    }

    pub fn new_lenient(rules: &Value) -> Self {
        let raw = unsafe { cbd_rs_new(rules as *const Value as *mut c_void) };
        BetterDeal { raw, callback: None }
    }

    pub fn compile_error(&self) -> Option<CsonpathError> {
        if self.raw.is_null() {
            return Some(CsonpathError::RuntimeError("out of memory".into()));
        }
        let kind = unsafe { cbd_rs_errno(self.raw) };
        if kind == CBD_EOK {
            None
        } else {
            Some(cbd_error(self.raw))
        }
    }

    pub fn is_valid(&self) -> bool {
        self.compile_error().is_none()
    }

    pub fn set_callback<F>(&mut self, f: F)
    where
        F: for<'a> FnMut(CBDCallbackContext<'a>) -> Result<(), CsonpathError> + 'static,
    {
        let state = Box::new(CBDCallbackState {
            f: Box::new(f),
            error: None,
        });
        let ptr = &*state as *const CBDCallbackState as *mut c_void;
        self.callback = Some(state);
        if !self.raw.is_null() {
            unsafe {
                cbd_rs_set_callback(self.raw, Some(cbd_callback_trampoline), ptr);
            }
        }
    }

    pub fn run(&mut self, input: &mut Value) -> Result<(), CsonpathError> {
        self.run_with(input, None, None)
    }

    pub fn run_with(
        &mut self,
        input: &mut Value,
        out: Option<&mut Value>,
        extra_roots: Option<&Value>,
    ) -> Result<(), CsonpathError> {
        if self.raw.is_null() {
            return Err(CsonpathError::RuntimeError("out of memory".into()));
        }
        if let Some(state) = self.callback.as_mut() {
            state.error = None;
        }
        let out_ptr = out.map_or(input as *mut Value, |o| o as *mut Value);
        let extra_ptr = extra_roots
            .map_or(std::ptr::null_mut(), |v| v as *const Value as *mut c_void);
        let rc = unsafe {
            cbd_rs_run(
                self.raw,
                input as *mut Value as *mut c_void,
                out_ptr as *mut c_void,
                extra_ptr,
            )
        };
        if let Some(state) = self.callback.as_mut() {
            if let Some(err) = state.error.take() {
                return Err(err);
            }
        }
        if rc < 0 {
            return Err(cbd_error(self.raw));
        }
        Ok(())
    }
}

impl Drop for BetterDeal {
    fn drop(&mut self) {
        if !self.raw.is_null() {
            unsafe { cbd_rs_destroy(self.raw) };
        }
        self.callback = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn test_find_first_simple() {
        let data = json!({"a": "hello"});
        let cp = CsonPath::new("$.a").unwrap();
        let r = cp.find_first(&data).unwrap();
        assert_eq!(r, Some(json!("hello")));
    }

    #[test]
    fn test_find_all_array() {
        let data = json!({"items": [{"x": 1}, {"x": 2}]});
        let cp = CsonPath::new("$.items[*].x").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([1, 2])));
    }

    #[test]
    fn test_recursive_descent() {
        let data = json!({"a": {"title": "A"}, "b": {"title": "B"}});
        let cp = CsonPath::new("$..title").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r.unwrap().as_array().unwrap().len(), 2);
    }

    #[test]
    fn test_filter_gt() {
        let data = json!({
            "store": {
                "book": [
                    {"title": "Cheap", "price": 5},
                    {"title": "Expensive", "price": 25}
                ]
            }
        });
        let cp = CsonPath::new("$.store.book[?(@.price > 20)].title").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!(["Expensive"])));
    }

    #[test]
    fn test_filter_ne() {
        let data = json!({"items": [{"x": 1}, {"x": 2}, {"x": 1}]});
        let cp = CsonPath::new("$.items[?(@.x != 1)]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r.unwrap().as_array().unwrap().len(), 1);
    }

    #[test]
    fn test_filter_eq_str() {
        let data = json!({"items": [{"name": "foo"}, {"name": "bar"}]});
        let cp = CsonPath::new("$.items[?(@.name == 'foo')]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([{"name": "foo"}])));
    }

    #[test]
    fn test_remove_obj() {
        let mut data = json!({"a": 1, "b": 2});
        let cp = CsonPath::new("$.a").unwrap();
        let count = cp.remove(&mut data).unwrap();
        assert_eq!(count, 1);
        assert!(data.get("a").is_none());
    }

    #[test]
    fn test_remove_array() {
        let mut data = json!({"items": ["a", "b", "c"]});
        let cp = CsonPath::new("$.items[1]").unwrap();
        let count = cp.remove(&mut data).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data["items"], json!(["a", "c"]));
    }

    #[test]
    fn test_update_or_create() {
        let mut data = json!({"a": {"b": 1}});
        let cp = CsonPath::new("$.a.b").unwrap();
        let count = cp.update_or_create(&mut data, json!(42)).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data["a"]["b"], json!(42));
    }

    #[test]
    fn test_update_or_create_create_nested_obj() {
        /* Creates the whole chain $.a.b.c: the C core clones each fresh
         * container into its parent (do_incref=1) then frees the temporary
         * with CSONPATH_REMOVE and keeps using it as context.  Must not keep
         * a dangling pointer into the freed temporary. */
        let mut data = json!({});
        let cp = CsonPath::new("$.a.b.c").unwrap();
        let count = cp.update_or_create(&mut data, json!(42)).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data, json!({"a": {"b": {"c": 42}}}));
    }

    #[test]
    fn test_update_or_create_create_single_obj() {
        let mut data = json!({});
        let cp = CsonPath::new("$.a.b").unwrap();
        let count = cp.update_or_create(&mut data, json!(42)).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data, json!({"a": {"b": 42}}));
    }

    #[test]
    fn test_update_or_create_create_after_array_pad() {
        /* Integer lookups: the fresh object is appended at the padded array
         * slot (index 5) while the freed temporary is still used as context. */
        let mut data = json!({"a": [1, 2, 3]});
        let cp = CsonPath::new("$.a[5].b").unwrap();
        let count = cp.update_or_create(&mut data, json!(42)).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data["a"], json!([1, 2, 3, null, null, {"b": 42}]));
    }

    #[test]
    fn test_update_or_create_huge_array_index_rejected() {
        /* Creating at a humongous index pads the array with null in a tight
         * loop (unbounded CPU + memory, same DoS as the Python backend).  The
         * backend must reject absurd gaps instead of allocating them. */
        let mut data = json!({"a": [1]});
        let cp = CsonPath::new("$.a[100000000]").unwrap();
        assert!(cp.update_or_create(&mut data, json!(42)).is_err());
    }

    #[test]
    fn test_empty_result() {
        let data = json!({"a": []});
        let cp = CsonPath::new("$.a[*]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, None);

        let mut cp = CsonPath::new("$.a[*]").unwrap();
        cp.set_return_empty_array(true);
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([])));
    }

    #[test]
    fn test_input_not_modified() {
        let data = json!({"items": [1, 2, 3]});
        let cp = CsonPath::new("$.items[*]").unwrap();
        let _ = cp.find_all(&data).unwrap();
        assert_eq!(data["items"], json!([1, 2, 3]));
    }

    #[test]
    fn test_invalid_path() {
        assert!(CsonPath::new("").is_err());
    }

    #[test]
    fn test_f64_cast_to_i64() {
        let data = json!({"price": 19.95});
        let cp = CsonPath::new("$[?(@.price > 20)]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, None);
    }

    #[test]
    fn test_union() {
        let data = json!({"a": 1, "b": 2, "c": 3});
        let cp = CsonPath::new("$.['a','b']").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([1, 2])));
    }

    #[test]
    fn test_subpath() {
        let data = json!({"a": "b", "b": 42});
        let cp = CsonPath::new("$[$.a]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([42])));
    }

    #[test]
    fn test_subpath_missing_prefix_does_not_crash() {
        /* The subpath $.nope resolves to nothing, so the walker feeds the
         * type-check accessors a NULL node.  rust_is_num/str dereference the
         * pointer unconditionally (json-c/Python checks are NULL-safe). */
        let data = json!({"a": "b", "b": 42});
        let cp = CsonPath::new("$[$.nope]").unwrap();
        // With runtime-error capture, the core reports the missing subpath
        // instead of silently returning Null; the important property here is
        // still that we do not panic or abort.
        assert!(matches!(
            cp.find_all(&data),
            Err(CsonpathError::RuntimeError(_))
        ));
    }

    #[test]
    fn test_remove_all_array_no_panic() {
        /* removing a whole array in one pass: rust_remove_child shrinks the
         * Vec (Vec::remove) while rust_array_iter_next still indexes it with
         * the length captured at iteration start.  Shrinking mid-iteration can
         * move the uncapped &a[i.idx] past the end -> index-out-of-bounds
         * panic. */
        let mut data = json!({"a": [1, 2, 3]});
        let cp = CsonPath::new("$.a.*").unwrap();
        let n = cp.remove(&mut data).unwrap();
        assert_eq!(n, 3);
        assert_eq!(data, json!({"a": []}));
    }

    #[test]
    fn test_filter_string_with_nul_no_panic() {
        /* a JSON string containing an embedded NUL (e.g. "\u0000") must not
         * make rust_get_str panic: CString::new() rejects interior NULs, so
         * the unwrap aborts the whole process through the extern "C" FFI
         * boundary.  json-c returns the raw char* and strcmp simply stops at
         * the first NUL; truncating to the first NUL reproduces that.
         * (the '>=' filter is used because '==' goes through rust_equal_str,
         * a direct Rust comparison that never touches GET_STR). */
        let data = json!([{"name": "fo\u{0}o"}]);
        let cp = CsonPath::new("$[?(@.name >= 'fo')]").unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([{"name": "fo\u{0}o"}])));
    }

    #[test]
    fn test_callback_sum() {
        let data = json!({"a": 1, "b": 2, "c": 3});
        let cp = CsonPath::new("$.*").unwrap();
        let mut sum = 0;
        let count = cp.callback(&mut data.clone(), |ctx| {
            if let Some(n) = ctx.current.as_i64() {
                sum += n;
            }
            Ok(())
        }).unwrap();
        assert_eq!(count, 3);
        assert_eq!(sum, 6);
    }

    #[test]
    fn test_callback_modify() {
        let mut data = json!({"a": 1, "b": 2});
        let cp = CsonPath::new("$.*").unwrap();
        let count = cp.callback(&mut data, |ctx| {
            if let Some(n) = ctx.current.as_i64() {
                *ctx.current = json!(n * 10);
            }
            Ok(())
        }).unwrap();
        assert_eq!(count, 2);
        assert_eq!(data["a"], json!(10));
        assert_eq!(data["b"], json!(20));
    }

    #[test]
    fn test_callback_abort() {
        let mut data = json!({"a": 1, "b": 2});
        let cp = CsonPath::new("$.*").unwrap();
        let result = cp.callback(&mut data, |_ctx| {
            Err(CsonpathError::NullResult)
        });
        assert!(result.is_err());
    }

    #[test]
    fn test_update_or_create_callback() {
        let mut data = json!({"a": {"b": 1}});
        let cp = CsonPath::new("$.a.b").unwrap();
        let count = cp.update_or_create_callback(&mut data, |ctx| {
            if let Some(n) = ctx.current.as_i64() {
                *ctx.current = json!(n + 100);
            }
            Ok(())
        }).unwrap();
        assert_eq!(count, 1);
        assert_eq!(data["a"]["b"], json!(101));
    }

    #[test]
    fn test_extra_roots_find_first() {
        let data = json!({"a": {"a": "oh"}});
        let mut cp = CsonPath::new("$.a[$1.b]").unwrap();
        cp.set_extra_roots(vec![json!({"b": "a"})]);
        let r = cp.find_first(&data).unwrap();
        assert_eq!(r, Some(json!("oh")));
    }

    #[test]
    fn test_extra_roots_find_all() {
        let data = json!({"items": {"a": 1, "b": 2}});
        let cp = CsonPath::builder("$.items[$1.key]")
            .extra_roots(vec![json!({"key": "a"})])
            .build()
            .unwrap();
        let r = cp.find_all(&data).unwrap();
        assert_eq!(r, Some(json!([1])));
    }

    #[test]
    fn test_extra_roots_replace() {
        let data = json!({"a": {"a": "oh", "b": "eh"}});
        let mut cp = CsonPath::new("$.a[$1.b]").unwrap();
        cp.set_extra_roots(vec![json!({"b": "a"})]);
        let r = cp.find_first(&data).unwrap();
        assert_eq!(r, Some(json!("oh")));

        cp.set_extra_roots(vec![json!({"b": "b"})]);
        let r = cp.find_first(&data).unwrap();
        assert_eq!(r, Some(json!("eh")));

        cp.clear_extra_roots();
        // Extra root index 0 is now out of bounds -> runtime error.
        assert!(matches!(
            cp.find_first(&data),
            Err(CsonpathError::RuntimeError(_))
        ));
    }

    #[test]
    fn test_auto_root() {
        let data = json!({"root": {"hello": "world"}});
        let cp = CsonPath::builder(".root.hello").auto_root(true).build().unwrap();
        let r = cp.find_first(&data).unwrap();
        assert_eq!(r, Some(json!("world")));
    }

    #[test]
    fn test_new_lenient_valid() {
        let cp = CsonPath::new_lenient("$.a");
        assert!(cp.is_valid());
        assert_eq!(cp.compile_error(), None);
    }

    #[test]
    fn test_new_lenient_invalid() {
        let cp = CsonPath::new_lenient("$.a[?!");
        assert!(!cp.is_valid());
        let err = cp.compile_error().expect("expected compile error");
        assert!(err.contains("column")); // message has column + explanation
    }

    #[test]
    fn test_exec_on_invalid_path_returns_runtime_error() {
        // The C core marks broken compiled paths with CSONPATH_INST_BROKEN
        // and reports the failure as a runtime error captured from the core.
        let cp = CsonPath::new_lenient("$.a[?!");
        let data = json!({"a": 1});
        assert!(matches!(
            cp.find_first(&data),
            Err(CsonpathError::RuntimeError(_))
        ));
        assert!(matches!(
            cp.find_all(&data),
            Err(CsonpathError::RuntimeError(_))
        ));
    }

    #[test]
    fn test_chain_compile_exec() {
        let data = json!({"items": [1, 2, 3]});
        let r = CsonPath::new("$.items[*]")
            .unwrap()
            .find_all(&data)
            .unwrap();
        assert_eq!(r, Some(json!([1, 2, 3])));
    }

    #[test]
    fn test_new_with_flags_basic() {
        let data = json!({"a": 1});
        let cp = CsonPath::new_with_flags("$.a", 0).unwrap();
        assert_eq!(cp.find_first(&data).unwrap(), Some(json!(1)));
    }

    #[test]
    fn test_new_with_flags_auto_root() {
        let data = json!({"root": {"hello": "world"}});
        let cp = CsonPath::new_with_flags(".root.hello", CSONPATH_AUTO_ROOT).unwrap();
        assert_eq!(cp.find_first(&data).unwrap(), Some(json!("world")));
    }

    #[test]
    fn test_new_with_flags_return_empty_array() {
        let data = json!({"a": []});
        let cp = CsonPath::new_with_flags("$.a[*]", CSONPATH_RETURN_EMPTY_ARRAY).unwrap();
        assert_eq!(cp.find_all(&data).unwrap(), Some(json!([])));
    }

    #[test]
    fn test_new_with_flags_invalid() {
        assert!(CsonPath::new_with_flags("$.a[?!", 0).is_err());
    }

    #[test]
    fn test_new_lenient_with_flags() {
        let data = json!({"a": []});
        let cp = CsonPath::new_lenient_with_flags("$.a[*]", CSONPATH_RETURN_EMPTY_ARRAY);
        assert!(cp.is_valid());
        assert_eq!(cp.find_all(&data).unwrap(), Some(json!([])));

        let broken = CsonPath::new_lenient_with_flags("$.a[?!", 0);
        assert!(!broken.is_valid());
    }

    #[test]
    fn test_runtime_error_capture() {
        clear_last_error();
        let cp = CsonPath::new("$1.foo").unwrap();
        let _ = cp.find_first(&json!({"foo": 1}));
        let err = last_error().expect("expected a runtime error");
        assert!(err.contains("extra root index 0 out of bounds"));
    }

    #[test]
    fn test_dollar_key_literal() {
        let data = json!({
            "aaaRefresh": {
                "$": {
                    "outCookie": "abc123",
                    "outRefreshPeriod": "600"
                }
            }
        });
        let cp = CsonPath::new("$.aaaRefresh[\"$\"].outCookie").unwrap();
        assert_eq!(cp.find_first(&data).unwrap(), Some(json!("abc123")));
    }

    /* ---- csonpathBetterDeal (C port of the CDJ rule engine) ---- */

    #[test]
    fn test_cbd_cp_only() {
        let rules = json!([
            ["cp", "$.a.b", "$.copied"],
            ["cp", "$.list[0]", "$.first"],
            ["cp", "$.list[2]", "$.last"]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({"a": {"b": 42}, "list": [7, 8, 9]});

        cbd.run(&mut data).unwrap();

        assert_eq!(data["copied"], json!(42));
        assert_eq!(data["first"], json!(7));
        assert_eq!(data["last"], json!(9));
        assert_eq!(data["a"]["b"], json!(42));
        assert_eq!(data["list"], json!([7, 8, 9]));
    }

    #[test]
    fn test_cbd_foreach_ref() {
        let rules = json!([
            ["foreach-ref", "$.items[*]",
                [["cp", "$2.name", "$.out[$1].name"]]],
            ["cp", "$.items[0].city", "$.first_city"]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({
            "items": [
                {"name": "Alice", "city": "Wonderland"},
                {"name": "Bob", "city": "Builderland"}
            ],
            "out": []
        });

        cbd.run(&mut data).unwrap();

        assert_eq!(data["out"], json!([{"name": "Alice"}, {"name": "Bob"}]));
        /* the cp after the foreach runs only once (skip test) */
        assert_eq!(data["first_city"], json!("Wonderland"));
    }

    #[test]
    fn test_cbd_foreach_ref_aliases() {
        let rules = json!([
            ["foreach-ref", "$.items[*]",
                [["cp", "$item.name", "$.out[$index].name"]]]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({
            "items": [{"name": "Alice"}, {"name": "Bob"}],
            "out": []
        });

        cbd.run(&mut data).unwrap();

        assert_eq!(data["out"], json!([{"name": "Alice"}, {"name": "Bob"}]));
    }

    #[test]
    fn test_cbd_foreach_ref_nested() {
        let rules = json!([
            ["foreach-ref", "$.groups[*]",
                [["foreach-ref", "$2.items[*]",
                    [["cp", "$2", "$.flat[$1]"]]]]]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({
            "groups": [{"items": [10, 20]}, {"items": [30]}],
            "flat": []
        });

        cbd.run(&mut data).unwrap();

        assert_eq!(data["flat"], json!([30, 20]));
    }

    #[test]
    fn test_cbd_program_is_reusable() {
        let rules = json!([
            ["foreach-ref", "$.nodes[*]",
                [["cp", "$2.labels", "$.rels[$1].labels"]], "$.rels"]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();

        let mut first = json!({"nodes": [{"labels": {"name": "a"}}]});
        cbd.run(&mut first).unwrap();
        assert_eq!(first["rels"][0]["labels"]["name"], json!("a"));

        /* compiled paths must not keep $1/$2 from the previous run */
        let mut second = json!({"nodes": [{"labels": {"name": "b"}}]});
        cbd.run(&mut second).unwrap();
        assert_eq!(second["rels"], json!([{"labels": {"name": "b"}}]));
    }

    #[test]
    fn test_cbd_mk_array_and_object() {
        let rules = json!([
            ["mk-array", "$.a"],
            ["mk-object", "$.b"],
            ["mk-object", "$.nested.deep"]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({});

        cbd.run(&mut data).unwrap();

        assert_eq!(data, json!({"a": [], "b": {}, "nested": {"deep": {}}}));
    }

    #[test]
    fn test_cbd_mk_overwrites_existing() {
        let rules = json!([["mk-array", "$.a"], ["mk-object", "$.b"]]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({"a": 1, "b": [2]});

        cbd.run(&mut data).unwrap();

        assert_eq!(data, json!({"a": [], "b": {}}));
    }

    #[test]
    fn test_cbd_mk_object_in_foreach_ref() {
        let rules = json!([
            ["foreach-ref", "$.items[*]", [["mk-object", "$.out[$1]"]]]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({"items": [10, 20]});

        cbd.run(&mut data).unwrap();

        assert_eq!(data["out"], json!([{}, {}]));
    }

    #[test]
    fn test_cbd_mk_bad_path() {
        let Err(err) = BetterDeal::new(&json!([["mk-array", "$.["]])) else {
            panic!("expected a compile error");
        };
        assert!(matches!(
            err,
            CsonpathError::CompileError(ref msg) if msg.contains("unclose union")
        ));
    }

    #[test]
    fn test_cbd_mk_non_string_path() {
        let Err(err) = BetterDeal::new(&json!([["mk-object", 42]])) else {
            panic!("expected a compile error");
        };
        match err {
            CsonpathError::CompileError(msg) => assert_eq!(msg, "path must be a string"),
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn test_cbd_set_native() {
        let rules = json!([
            ["set", "$.greeting", "hello"],
            ["set", "$.count", 3],
            ["set", "$.enabled", true],
            ["set", "$.nothing", null],
            ["change-val", "$.nested", {"k": [1, 2]}]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({});

        cbd.run(&mut data).unwrap();

        assert_eq!(
            data,
            json!({
                "greeting": "hello",
                "count": 3,
                "enabled": true,
                "nothing": null,
                "nested": {"k": [1, 2]}
            })
        );
    }

    #[test]
    fn test_cbd_set_is_reusable() {
        let rules = json!([["set", "$.status", "active"]]);
        let mut cbd = BetterDeal::new(&rules).unwrap();

        let mut first = json!({});
        cbd.run(&mut first).unwrap();
        let mut second = json!({"keep": 1});
        cbd.run(&mut second).unwrap();

        assert_eq!(first, json!({"status": "active"}));
        assert_eq!(second, json!({"keep": 1, "status": "active"}));
    }

    #[test]
    fn test_cbd_set_under_foreach_ref() {
        let rules = json!([
            ["foreach-ref", "$.items[*]", [["set", "$.out[$1]", "x"]]]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        let mut data = json!({"items": [{"value": 10}, {"value": 20}]});

        cbd.run(&mut data).unwrap();

        assert_eq!(data["out"], json!(["x", "x"]));
    }

    #[test]
    fn test_cbd_set_bad_path() {
        let Err(err) = BetterDeal::new(&json!([["set", "$.[", 1]])) else {
            panic!("expected a compile error");
        };
        assert!(matches!(
            err,
            CsonpathError::CompileError(ref msg) if msg.contains("unclose union")
        ));
    }

    #[test]
    fn test_cbd_set_missing_value() {
        let Err(err) = BetterDeal::new(&json!([["set", "$.a"]])) else {
            panic!("expected a compile error");
        };
        assert!(matches!(
            err,
            CsonpathError::CompileError(ref msg) if msg.contains("set needs a value")
        ));
    }

    #[test]
    fn test_cbd_callback_dispatch() {
        let rules = json!([
            ["cp", "$.user.name", "$.name"],
            ["set", "$.greeting", "hello"],
            ["cp", "$.user.age", "$.age"],
            ["custom", "$.role", "admin"],
            ["set", "$.count", 3]
        ]);
        let mut cbd = BetterDeal::new(&rules).unwrap();

        cbd.set_callback(|ctx: CBDCallbackContext<'_>| {
            let line = ctx.line;
            if line[0].as_str() == Some("custom") {
                /* out is a distinct document: input is readable */
                assert_eq!(
                    ctx.input_ref().map(|v| v["user"]["name"].clone()),
                    Some(json!("alice"))
                );
                let path = line[1].as_str().unwrap();
                let cp = CsonPath::new(path)?;
                cp.update_or_create(ctx.output, line[2].clone())?;
            }
            Ok(())
        });

        let mut input = json!({"user": {"name": "alice", "age": 30}});
        let mut output = json!({});
        cbd.run_with(&mut input, Some(&mut output), None).unwrap();

        assert_eq!(output["name"], json!("alice"));
        assert_eq!(output["age"], json!(30));
        assert_eq!(output["greeting"], json!("hello"));
        assert_eq!(output["role"], json!("admin"));
        assert_eq!(output["count"], json!(3));
        /* cp reads in, the callback writes out */
        assert!(input.get("name").is_none());
        assert!(input.get("age").is_none());
    }

    #[test]
    fn test_cbd_error_bad_path() {
        let rules = json!([["cp", "$.[", "$.b"]]);
        let Err(err) = BetterDeal::new(&rules) else {
            panic!("expected a compile error");
        };
        match err {
            CsonpathError::CompileError(msg) => {
                assert!(msg.contains("unclose union"), "unexpected message: {msg}");
            }
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn test_cbd_error_rules_must_be_array() {
        let Err(err) = BetterDeal::new(&json!({"not": "an array"})) else {
            panic!("expected a compile error");
        };
        match err {
            CsonpathError::CompileError(msg) => assert_eq!(msg, "rules must be an array"),
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn test_cbd_error_empty_cp_sources() {
        let Err(err) = BetterDeal::new(&json!([["cp", [], "$.b"]])) else {
            panic!("expected a compile error");
        };
        match err {
            CsonpathError::CompileError(msg) => {
                assert!(msg.contains("source list is empty"), "unexpected message: {msg}");
            }
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn test_cbd_error_non_string_path() {
        let Err(err) = BetterDeal::new(&json!([["cp", "$.a", 42]])) else {
            panic!("expected a compile error");
        };
        match err {
            CsonpathError::CompileError(msg) => assert_eq!(msg, "path must be a string"),
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn test_cbd_broken_program_stays_broken() {
        let rules = json!([["cp", "$.[", "$.b"]]);
        let mut cbd = BetterDeal::new_lenient(&rules);
        assert!(cbd.compile_error().is_some());

        /* CBD_BROKEN guard: run must not touch the document and must keep
         * the compile error instead of clearing it. */
        let mut data = json!({"a": {"b": 1}});
        let err = cbd.run(&mut data).unwrap_err();
        assert!(matches!(
            err,
            CsonpathError::CompileError(ref msg) if msg.contains("unclose union")
        ));
        assert_eq!(data, json!({"a": {"b": 1}}));
    }

    #[test]
    fn test_cbd_callback_in_place() {
        let rules = json!([["mark", "$.x"]]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        cbd.set_callback(|ctx: CBDCallbackContext<'_>| {
            /* in-place run: out aliases in, so input_ref is None */
            assert!(ctx.input_ref().is_none());
            assert_eq!(ctx.line[0], json!("mark"));
            ctx.output["touched"] = json!(true);
            Ok(())
        });

        let mut data = json!({"x": 1});
        cbd.run(&mut data).unwrap();
        assert_eq!(data, json!({"x": 1, "touched": true}));
    }

    #[test]
    fn test_cbd_callback_failure() {
        let rules = json!([["mark", "$.a", 1]]);
        let mut cbd = BetterDeal::new(&rules).unwrap();
        cbd.set_callback(|_: CBDCallbackContext<'_>| {
            Err(CsonpathError::RuntimeError("callback nope".into()))
        });

        let mut data = json!({});
        let err = cbd.run(&mut data).unwrap_err();
        assert!(matches!(
            err,
            CsonpathError::RuntimeError(ref msg) if msg == "callback nope"
        ));
    }
}
