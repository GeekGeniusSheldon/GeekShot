//! A USB device whose driver is WinUSB, found and opened (Windows): the builder's own controller drivers'
//! ([`crate::switch2`]'s command interface, [`crate::gamecube`]'s adapter).
//!
//! WinUSB's devices have no class of their own to look them up by: each gets the interface class its driver package
//! names, the `DeviceInterfaceGUIDs` value in the device's registry key (a device's own descriptors for the Switch 2
//! Pro's second interface; the package Zadig installs for the GameCube adapter). So the class is read from there, as
//! libusb's WinUSB backend does (libusb/os/windows_winusb.c), then the device's path among that class's interfaces.

#![allow(unsafe_code)]

use windows_sys::Win32::Devices::DeviceAndDriverInstallation::{
    DICS_FLAG_GLOBAL, DIGCF_ALLCLASSES, DIGCF_DEVICEINTERFACE, DIGCF_PRESENT, DIREG_DEV, HDEVINFO,
    SP_DEVICE_INTERFACE_DATA, SP_DEVICE_INTERFACE_DETAIL_DATA_W, SP_DEVINFO_DATA, SetupDiDestroyDeviceInfoList,
    SetupDiEnumDeviceInfo, SetupDiEnumDeviceInterfaces, SetupDiGetClassDevsW, SetupDiGetDeviceInstanceIdW,
    SetupDiGetDeviceInterfaceDetailW, SetupDiOpenDevRegKey,
};
use windows_sys::Win32::Foundation::{GENERIC_READ, GENERIC_WRITE, HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FILE_FLAG_OVERLAPPED, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows_sys::Win32::System::Registry::{KEY_READ, RegCloseKey, RegQueryValueExW};
use windows_sys::core::GUID;

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain([0]).collect()
}

/// `VID_xxxx&PID_xxxx`, with `&MI_xx` for interface `mi` of a device of several: how a device's instance ID and its
/// interfaces' paths name it (paths in lower case).
#[must_use]
pub fn ids(vid: u16, pid: u16, mi: Option<u8>) -> String {
    let mut s = format!("VID_{vid:04X}&PID_{pid:04X}");
    if let Some(mi) = mi {
        s.push_str(&format!("&MI_{mi:02X}"));
    }
    s
}

/// The device path of the device `vid`:`pid` (its interface `mi`, of a device of several) among the present
/// interfaces of the class `guid`, NUL-ended.
#[must_use]
pub fn find_path(guid: &GUID, vid: u16, pid: u16, mi: Option<u8>) -> Option<Vec<u16>> {
    let want = ids(vid, pid, mi).to_lowercase();
    // SAFETY: a class's present interfaces listed, the list destroyed below.
    let set: HDEVINFO = unsafe {
        SetupDiGetClassDevsW(guid, std::ptr::null(), std::ptr::null_mut(), DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
    };
    if set == INVALID_HANDLE_VALUE as HDEVINFO {
        return None;
    }
    let mut found = None;
    let mut i = 0u32;
    loop {
        // SAFETY: a zeroed SP_DEVICE_INTERFACE_DATA with its size set is the call's input.
        let mut ifc: SP_DEVICE_INTERFACE_DATA = unsafe { std::mem::zeroed() };
        ifc.cbSize = std::mem::size_of::<SP_DEVICE_INTERFACE_DATA>() as u32;
        // SAFETY: the set is open; ifc's size set.
        if unsafe { SetupDiEnumDeviceInterfaces(set, std::ptr::null(), guid, i, &mut ifc) } == 0 {
            break;
        }
        i += 1;
        // (the detail: its size, then the path in UTF-16 after it)
        let mut room = vec![0u64; 160];
        let detail = room.as_mut_ptr().cast::<SP_DEVICE_INTERFACE_DETAIL_DATA_W>();
        // SAFETY: room is large and aligned enough; its cbSize is the structure's own, as the call requires.
        unsafe { (*detail).cbSize = std::mem::size_of::<SP_DEVICE_INTERFACE_DETAIL_DATA_W>() as u32 };
        // SAFETY: as above; the size passed is room's.
        let ok = unsafe {
            SetupDiGetDeviceInterfaceDetailW(
                set,
                &ifc,
                detail,
                (room.len() * 8) as u32,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };
        if ok == 0 {
            continue;
        }
        // SAFETY: the path follows the size field, NUL-ended, inside room.
        let path: Vec<u16> = unsafe {
            let p = std::ptr::addr_of!((*detail).DevicePath).cast::<u16>();
            let max = (room.len() * 8 - 4) / 2;
            let n = (0..max).take_while(|&k| *p.add(k) != 0).count();
            std::slice::from_raw_parts(p, n).to_vec()
        };
        if String::from_utf16_lossy(&path).to_lowercase().contains(&want) {
            found = Some(path.into_iter().chain([0]).collect());
            break;
        }
    }
    // SAFETY: the set made above, destroyed once.
    unsafe { SetupDiDestroyDeviceInfoList(set) };
    found
}

/// The WinUSB interface class of the device `vid`:`pid` (its interface `mi`, of a device of several), read from the
/// device's registry key (`DeviceInterfaceGUIDs`, else `DeviceInterfaceGUID`): `None` when no present device of those
/// ids has one (not plugged in, or not on WinUSB).
#[must_use]
pub fn interface_class(vid: u16, pid: u16, mi: Option<u8>) -> Option<GUID> {
    let want = ids(vid, pid, mi);
    let usb = wide("USB");
    // SAFETY: every present USB device listed, the list destroyed below.
    let set: HDEVINFO = unsafe {
        SetupDiGetClassDevsW(std::ptr::null(), usb.as_ptr(), std::ptr::null_mut(), DIGCF_PRESENT | DIGCF_ALLCLASSES)
    };
    if set == INVALID_HANDLE_VALUE as HDEVINFO {
        return None;
    }
    let mut found = None;
    let mut i = 0u32;
    loop {
        // SAFETY: a zeroed SP_DEVINFO_DATA with its size set.
        let mut dev: SP_DEVINFO_DATA = unsafe { std::mem::zeroed() };
        dev.cbSize = std::mem::size_of::<SP_DEVINFO_DATA>() as u32;
        // SAFETY: the set is open.
        if unsafe { SetupDiEnumDeviceInfo(set, i, &mut dev) } == 0 {
            break;
        }
        i += 1;
        let mut id = [0u16; 400];
        // SAFETY: id's room passed.
        if unsafe { SetupDiGetDeviceInstanceIdW(set, &dev, id.as_mut_ptr(), 400, std::ptr::null_mut()) } == 0 {
            continue;
        }
        let n = id.iter().position(|&c| c == 0).unwrap_or(400);
        if !instance_is(&String::from_utf16_lossy(&id[..n]), &want, mi.is_none()) {
            continue;
        }
        // SAFETY: the device's own registry key, closed below.
        let key = unsafe { SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ) };
        if key.is_null() || std::ptr::eq(key, INVALID_HANDLE_VALUE) {
            continue;
        }
        let mut text = [0u16; 256];
        for name in ["DeviceInterfaceGUIDs", "DeviceInterfaceGUID"] {
            let n = wide(name);
            let mut size = (text.len() as u32 - 1) * 2;
            let mut ty = 0u32;
            // SAFETY: the key is open; text's room passed in bytes.
            let r = unsafe {
                RegQueryValueExW(key, n.as_ptr(), std::ptr::null(), &mut ty, text.as_mut_ptr().cast(), &mut size)
            };
            if r == 0 {
                break;
            }
        }
        // SAFETY: the key opened above.
        unsafe { RegCloseKey(key) };
        let n = text.iter().position(|&c| c == 0).unwrap_or(text.len());
        found = guid_of(&String::from_utf16_lossy(&text[..n]));
        if found.is_some() {
            break;
        }
    }
    // SAFETY: the set made above.
    unsafe { SetupDiDestroyDeviceInfoList(set) };
    found
}

/// Whether the device instance ID `id` (`USB\VID_xxxx&PID_xxxx[&MI_xx]\...`) is of `want` ([`ids`]); `whole`: the
/// device itself, not one of its interfaces.
#[must_use]
pub fn instance_is(id: &str, want: &str, whole: bool) -> bool {
    let id = id.to_ascii_uppercase();
    let Some(rest) = id.split('\\').nth(1) else { return false };
    if whole { rest == want } else { rest.contains(want) }
}

/// `{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}` read.
#[must_use]
pub fn guid_of(s: &str) -> Option<GUID> {
    let h = s.trim().trim_start_matches('{');
    let h: String = h.chars().take_while(|&c| c != '}').filter(|&c| c != '-').collect();
    if h.len() != 32 || !h.is_ascii() {
        return None;
    }
    let byte = |k: usize| u8::from_str_radix(&h[2 * k..2 * k + 2], 16).ok();
    Some(GUID {
        data1: u32::from_str_radix(&h[0..8], 16).ok()?,
        data2: u16::from_str_radix(&h[8..12], 16).ok()?,
        data3: u16::from_str_radix(&h[12..16], 16).ok()?,
        data4: [byte(8)?, byte(9)?, byte(10)?, byte(11)?, byte(12)?, byte(13)?, byte(14)?, byte(15)?],
    })
}

/// The device at `path` (NUL-ended) opened to read and write, overlapped as WinUSB needs; the caller owns the handle.
#[must_use]
pub fn open_file(path: &[u16]) -> Option<HANDLE> {
    // SAFETY: a NUL-ended path; the handle is owned by the caller.
    let h = unsafe {
        CreateFileW(
            path.as_ptr(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            std::ptr::null(),
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            std::ptr::null_mut(),
        )
    };
    (h != INVALID_HANDLE_VALUE).then_some(h)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_device_and_its_interface_are_named_as_windows_names_them() {
        assert_eq!(ids(0x057e, 0x2069, Some(1)), "VID_057E&PID_2069&MI_01");
        assert_eq!(ids(0x057e, 0x0337, None), "VID_057E&PID_0337");
        // (an interface of a device of several: its own ID has &MI_xx; a whole device's ID is its ids alone)
        assert!(instance_is(r"USB\VID_057E&PID_2069&MI_01\7&2C7E8B3&0&0001", "VID_057E&PID_2069&MI_01", false));
        assert!(instance_is(r"USB\VID_057E&PID_0337\5&1A2B3C4D&0&3", "VID_057E&PID_0337", true));
        assert!(instance_is(r"usb\vid_057e&pid_0337\5&1a2b3c4d&0&3", "VID_057E&PID_0337", true), "any case");
        assert!(!instance_is(r"USB\VID_057E&PID_03370\5&1&0&3", "VID_057E&PID_0337", true), "another product");
        assert!(!instance_is(r"HID\VID_057E&PID_0337\5&1&0&3", "VID_057E&PID_0337&MI_00", false));
        assert!(!instance_is("no backslash", "VID_057E&PID_0337", true));
    }

    #[test]
    fn a_registry_guid_is_read_or_refused() {
        let g = guid_of("{88BAE032-5A81-49F0-BC3D-A4FF138216D6}").unwrap();
        assert_eq!((g.data1, g.data2, g.data3), (0x88ba_e032, 0x5a81, 0x49f0));
        assert_eq!(g.data4, [0xbc, 0x3d, 0xa4, 0xff, 0x13, 0x82, 0x16, 0xd6]);
        assert!(guid_of("88bae032-5a81-49f0-bc3d-a4ff138216d6").is_some(), "without braces");
        assert!(guid_of("{88BAE032-5A81-49F0-BC3D}").is_none(), "short");
        assert!(guid_of("{88BAE032-5A81-49F0-BC3D-A4FF138216DZ}").is_none(), "not hex");
        assert!(guid_of("{88BAE032-5A81-49F0-BC3D-A4FF138216é}").is_none(), "not ASCII");
    }
}
