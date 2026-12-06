//! MiTahoe: where the Vulkan entry point comes from.
//!
//! Desktop Linux and macOS go through the system loader (`ash::Entry::load`).
//! On Android the app chooses the driver: `MITAHOE_VK_ICD` names an ICD shared
//! object to load directly (Mesa Turnip for Adreno, bundled or imported), whose
//! `vk_icdGetInstanceProcAddr` (or plain `vkGetInstanceProcAddr`) becomes the
//! entry; unset, the system loader (`libvulkan.so`, Qualcomm's driver) is used.
//! SPDX-License-Identifier: GPL-2.0-or-later

use ash::vk;

pub(crate) fn load() -> Result<ash::Entry, String> {
    #[cfg(target_os = "android")]
    {
        if let Some(path) = std::env::var_os("MITAHOE_VK_ICD") {
            if !path.is_empty() {
                return unsafe { load_icd(&path) };
            }
        }
    }
    unsafe { ash::Entry::load() }.map_err(|e| e.to_string())
}

#[cfg(target_os = "android")]
unsafe fn load_icd(path: &std::ffi::OsStr) -> Result<ash::Entry, String> {
    use std::ffi::{c_char, c_int, c_void, CString};
    use std::os::unix::ffi::OsStrExt;
    extern "C" {
        fn dlopen(filename: *const c_char, flag: c_int) -> *mut c_void;
        fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
        fn dlerror() -> *const c_char;
    }
    const RTLD_NOW: c_int = 2;
    let c_path = CString::new(path.as_bytes()).map_err(|_| "driver path has a NUL byte".to_string())?;
    let handle = dlopen(c_path.as_ptr(), RTLD_NOW);
    if handle.is_null() {
        let e = dlerror();
        let msg = if e.is_null() { String::from("unknown") } else { std::ffi::CStr::from_ptr(e).to_string_lossy().into_owned() };
        return Err(format!("dlopen {}: {msg}", path.to_string_lossy()));
    }
    // The loader-ICD interface first: an ICD wants to be told the interface version before use.
    let negotiate = dlsym(handle, c"vk_icdNegotiateLoaderICDInterfaceVersion".as_ptr());
    if !negotiate.is_null() {
        let f: unsafe extern "system" fn(*mut u32) -> vk::Result = std::mem::transmute(negotiate);
        let mut version: u32 = 5;
        let _ = f(&mut version);
    }
    let mut gipa = dlsym(handle, c"vk_icdGetInstanceProcAddr".as_ptr());
    if gipa.is_null() {
        gipa = dlsym(handle, c"vkGetInstanceProcAddr".as_ptr());
    }
    if gipa.is_null() {
        return Err(format!("{} exports no vkGetInstanceProcAddr", path.to_string_lossy()));
    }
    let static_fn = vk::StaticFn { get_instance_proc_addr: std::mem::transmute(gipa) };
    // The library stays loaded for the life of the process, as the engine's does.
    Ok(ash::Entry::from_static_fn(static_fn))
}
