//! Plugin loading through the plain C ABI described in cpp/include/gwx_plugin.h.

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int, c_void};

use crate::http::Response;

pub const ABI_VERSION: u32 = 1;
pub const CONTINUE: c_int = 0;
pub const STOP: c_int = 1;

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
pub struct GwxPluginDesc {
    pub abi_version: u32,
    pub name: *const c_char,
    pub init: Option<extern "C" fn(*mut *mut c_void, *const c_char, *mut c_char, usize) -> c_int>,
    pub shutdown: Option<extern "C" fn(*mut c_void)>,
    pub on_request: Option<
        extern "C" fn(
            *mut c_void,
            *const c_char,
            *const c_char,
            *const c_char,
            *const GwxResp,
        ) -> c_int,
    >,
    pub on_response: Option<extern "C" fn(*mut c_void, *const GwxResp) -> c_int>,
}

#[cfg(unix)]
#[cfg_attr(not(target_os = "macos"), link(name = "dl"))]
extern "C" {
    fn dlopen(filename: *const c_char, flag: c_int) -> *mut c_void;
    fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
    fn dlclose(handle: *mut c_void) -> c_int;
    fn dlerror() -> *mut c_char;
}

#[cfg(windows)]
#[link(name = "kernel32")]
extern "system" {
    fn LoadLibraryA(name: *const u8) -> *mut c_void;
    fn GetProcAddress(handle: *mut c_void, name: *const u8) -> *mut c_void;
    fn FreeLibrary(handle: *mut c_void) -> i32;
}

pub struct Loaded {
    pub name: String,
    pub handle: *mut c_void,
    pub desc: *const GwxPluginDesc,
    pub user: *mut c_void,
}

// The host treats loaded plugins as shared immutable state: init() runs once
// before threads start and each entry point is called from worker threads.
unsafe impl Send for Loaded {}
unsafe impl Sync for Loaded {}

impl Loaded {
    pub fn on_request(&self, req: &crate::http::Request, resp: &mut Response) -> c_int {
        let desc = unsafe { &*self.desc };
        let cb = match desc.on_request {
            Some(cb) => cb,
            None => return CONTINUE,
        };
        let method = CString::new(req.method.as_str()).unwrap_or_default();
        let path = CString::new(req.path.as_str()).unwrap_or_default();
        let query = CString::new(req.query.as_str()).unwrap_or_default();
        let mut vtable = make_vtable(resp);
        cb(
            self.user,
            method.as_ptr(),
            path.as_ptr(),
            query.as_ptr(),
            &mut vtable as *mut GwxResp,
        )
    }

    pub fn on_response(&self, resp: &mut Response) {
        let desc = unsafe { &*self.desc };
        if let Some(cb) = desc.on_response {
            let mut vtable = make_vtable(resp);
            cb(self.user, &mut vtable as *mut GwxResp);
        }
    }
}

impl Drop for Loaded {
    fn drop(&mut self) {
        if self.desc.is_null() {
            return;
        }
        let desc = unsafe { &*self.desc };
        if let Some(shutdown) = desc.shutdown {
            shutdown(self.user);
        }
        if !self.handle.is_null() {
            #[cfg(unix)]
            unsafe {
                dlclose(self.handle);
            }
            #[cfg(windows)]
            unsafe {
                FreeLibrary(self.handle);
            }
        }
    }
}

fn make_vtable(resp: &mut Response) -> GwxResp {
    GwxResp {
        ctx: resp as *mut Response as *mut c_void,
        set_header: Some(bridge_set_header),
        remove_header: Some(bridge_remove_header),
        get_header: Some(bridge_get_header),
        reply: Some(bridge_reply),
    }
}

extern "C" fn bridge_set_header(ctx: *mut c_void, name: *const c_char, value: *const c_char) {
    if ctx.is_null() || name.is_null() || value.is_null() {
        return;
    }
    let resp = unsafe { &mut *(ctx as *mut Response) };
    let name = unsafe { CStr::from_ptr(name) }.to_string_lossy().to_string();
    let value = unsafe { CStr::from_ptr(value) }.to_string_lossy().to_string();
    resp.set_header(&name, &value);
}

extern "C" fn bridge_remove_header(ctx: *mut c_void, name: *const c_char) {
    if ctx.is_null() || name.is_null() {
        return;
    }
    let resp = unsafe { &mut *(ctx as *mut Response) };
    let name = unsafe { CStr::from_ptr(name) }.to_string_lossy().to_string();
    resp.remove_header(&name);
}

extern "C" fn bridge_get_header(ctx: *mut c_void, name: *const c_char) -> *const c_char {
    if ctx.is_null() || name.is_null() {
        return std::ptr::null();
    }
    let resp = unsafe { &*(ctx as *const Response) };
    let name = unsafe { CStr::from_ptr(name) }.to_string_lossy().to_string();
    match resp.header(&name) {
        Some(value) => value.as_ptr() as *const c_char,
        None => std::ptr::null(),
    }
}

extern "C" fn bridge_reply(
    ctx: *mut c_void,
    status: c_int,
    content_type: *const c_char,
    body: *const c_char,
    len: usize,
) -> c_int {
    if ctx.is_null() {
        return -1;
    }
    let resp = unsafe { &mut *(ctx as *mut Response) };
    resp.status = status as u16;
    resp.body = if body.is_null() || len == 0 {
        Vec::new()
    } else {
        unsafe { std::slice::from_raw_parts(body as *const u8, len) }.to_vec()
    };
    if !content_type.is_null() {
        let ct = unsafe { CStr::from_ptr(content_type) }
            .to_string_lossy()
            .to_string();
        resp.set_header("Content-Type", &ct);
    }
    0
}

fn last_error() -> String {
    #[cfg(unix)]
    unsafe {
        let e = dlerror();
        if e.is_null() {
            return String::new();
        }
        CStr::from_ptr(e).to_string_lossy().to_string()
    }
    #[cfg(windows)]
    {
        String::from("LoadLibrary failed")
    }
}

pub fn load(path: &str, conf: &str) -> Result<Loaded, String> {
    #[cfg(unix)]
    let handle = {
        let cpath = CString::new(path).map_err(|_| "bad plugin path".to_string())?;
        let h = unsafe { dlopen(cpath.as_ptr(), 2 /* RTLD_NOW */) };
        if h.is_null() {
            return Err(format!("cannot load plugin {}: {}", path, last_error()));
        }
        h
    };
    #[cfg(windows)]
    let handle = {
        let cpath = CString::new(path).map_err(|_| "bad plugin path".to_string())?;
        let h = unsafe { LoadLibraryA(cpath.as_ptr() as *const u8) };
        if h.is_null() {
            return Err(format!("cannot load plugin {}", path));
        }
        h
    };

    let symbol = CString::new("gwx_plugin_entry").unwrap();
    #[cfg(unix)]
    let entry = unsafe { dlsym(handle, symbol.as_ptr()) };
    #[cfg(windows)]
    let entry = unsafe { GetProcAddress(handle, symbol.as_ptr() as *const u8) };
    if entry.is_null() {
        return Err(format!("plugin {} has no gwx_plugin_entry", path));
    }
    let entry: extern "C" fn() -> *const GwxPluginDesc = unsafe { std::mem::transmute(entry) };
    let desc = entry();
    if desc.is_null() {
        return Err(format!("plugin {} returned a null descriptor", path));
    }
    let abi = unsafe { (*desc).abi_version };
    if abi != ABI_VERSION {
        return Err(format!(
            "plugin {} ABI mismatch: {} != {}",
            path, abi, ABI_VERSION
        ));
    }
    let name = unsafe {
        if (*desc).name.is_null() {
            path.to_string()
        } else {
            CStr::from_ptr((*desc).name).to_string_lossy().to_string()
        }
    };
    let mut user: *mut c_void = std::ptr::null_mut();
    if let Some(init) = unsafe { (*desc).init } {
        let cconf = CString::new(conf).unwrap_or_default();
        let mut err = [0i8; 256];
        let rc = init(
            &mut user,
            cconf.as_ptr(),
            err.as_mut_ptr() as *mut c_char,
            err.len(),
        );
        if rc != 0 {
            let msg = unsafe { CStr::from_ptr(err.as_ptr()) }
                .to_string_lossy()
                .to_string();
            return Err(format!("plugin {} init failed: {}", name, msg));
        }
    }
    Ok(Loaded {
        name,
        handle,
        desc,
        user,
    })
}
