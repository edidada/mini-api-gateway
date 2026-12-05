//! Reference plugin: adds a configurable response header.
//!
//! Implements the same plain C ABI as cpp/include/gwx_plugin.h, so the
//! gateway can load it without any Rust specific glue.

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int, c_void};

const ABI_VERSION: u32 = 1;

#[repr(C)]
pub struct GwxResp {
    pub ctx: *mut c_void,
    pub set_header: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char)>,
    pub remove_header: Option<extern "C" fn(*mut c_void, *const c_char)>,
    pub get_header: Option<extern "C" fn(*mut c_void, *const c_char) -> *const c_char>,
    pub reply:
        Option<extern "C" fn(*mut c_void, c_int, *const c_char, *const c_char, usize) -> c_int>,
}

#[repr(C)]
pub struct GwxPlugin {
    pub abi_version: u32,
    pub name: *const c_char,
    pub init: Option<extern "C" fn(*mut *mut c_void, *const c_char, *mut c_char, usize) -> c_int>,
    pub shutdown: Option<extern "C" fn(*mut c_void)>,
    pub on_request:
        Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, *const c_char, *const GwxResp) -> c_int>,
    pub on_response: Option<extern "C" fn(*mut c_void, *const GwxResp) -> c_int>,
}

unsafe impl Send for GwxPlugin {}
unsafe impl Sync for GwxPlugin {}

struct State {
    header: CString,
    value: CString,
}

extern "C" fn plugin_init(
    user: *mut *mut c_void,
    conf: *const c_char,
    err: *mut c_char,
    errlen: usize,
) -> c_int {
    let text = if conf.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(conf) }.to_string_lossy().to_string()
    };
    let mut header = String::from("X-Powered-By");
    let mut value = String::from("mini-api-gateway");
    for line in text.lines() {
        if let Some(eq) = line.find('=') {
            let key = line[..eq].trim();
            let val = line[eq + 1..].trim();
            if key == "response_header" && !val.is_empty() {
                header = val.to_string();
            } else if key == "response_value" {
                value = val.to_string();
            }
        }
    }
    match (CString::new(header), CString::new(value)) {
        (Ok(h), Ok(v)) => {
            let state = Box::into_raw(Box::new(State { header: h, value: v }));
            unsafe {
                *user = state as *mut c_void;
            }
            0
        }
        _ => {
            if !err.is_null() && errlen > 0 {
                let msg = b"invalid header value\0";
                let n = msg.len().min(errlen);
                unsafe {
                    std::ptr::copy_nonoverlapping(msg.as_ptr(), err as *mut u8, n);
                    *err.add(n - 1) = 0;
                }
            }
            -1
        }
    }
}

extern "C" fn plugin_shutdown(user: *mut c_void) {
    if !user.is_null() {
        unsafe {
            drop(Box::from_raw(user as *mut State));
        }
    }
}

extern "C" fn plugin_on_request(
    _user: *mut c_void,
    _method: *const c_char,
    _path: *const c_char,
    _query: *const c_char,
    _resp: *const GwxResp,
) -> c_int {
    0
}

extern "C" fn plugin_on_response(user: *mut c_void, resp: *const GwxResp) -> c_int {
    if user.is_null() || resp.is_null() {
        return 0;
    }
    let state = unsafe { &*(user as *const State) };
    let r = unsafe { &*resp };
    if let Some(set_header) = r.set_header {
        set_header(r.ctx, state.header.as_ptr(), state.value.as_ptr());
    }
    0
}

static DESC: GwxPlugin = GwxPlugin {
    abi_version: ABI_VERSION,
    name: b"header_plugin\0".as_ptr() as *const c_char,
    init: Some(plugin_init),
    shutdown: Some(plugin_shutdown),
    on_request: Some(plugin_on_request),
    on_response: Some(plugin_on_response),
};

#[no_mangle]
pub extern "C" fn gwx_plugin_entry() -> *const GwxPlugin {
    &DESC
}
