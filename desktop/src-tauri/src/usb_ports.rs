use serde::Serialize;
use std::ffi::OsString;
use std::os::windows::ffi::OsStringExt;
use std::os::windows::fs::OpenOptionsExt;
use std::os::windows::io::AsRawHandle;
use std::path::PathBuf;
use std::ptr::null_mut;
use std::time::{Duration, Instant};
use windows_sys::Win32::Devices::DeviceAndDriverInstallation::*;
use windows_sys::Win32::Devices::Usb::{
    DeviceConnected, DeviceFailedEnumeration, DeviceGeneralFailure, NoDeviceConnected,
    GUID_DEVINTERFACE_USB_HUB, IOCTL_USB_GET_HUB_INFORMATION_EX,
    IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, USB_HUB_INFORMATION_EX,
    USB_NODE_CONNECTION_INFORMATION_EX,
};
use windows_sys::Win32::Foundation::{GetLastError, ERROR_NO_MORE_ITEMS};
use windows_sys::Win32::System::IO::DeviceIoControl;
use windows_sys::Win32::UI::Shell::{SHGetFolderPathW, CSIDL_PROGRAM_FILES, CSIDL_SYSTEM};

use crate::connections::{self, AttachedDevice, MountTarget};

#[derive(Clone, Copy, Debug, Eq, PartialEq, Serialize)]
#[serde(tag = "state", rename_all = "camelCase")]
pub(crate) enum Enumeration {
    Ready,
    Pending,
    Unknown,
    HubFailure,
    Failed { code: u32, repairable: bool },
}

struct Node {
    port: u32,
    instance: String,
    status: u32,
    problem: u32,
}

pub(crate) struct Hub {
    controller: String,
    instance: String,
    nodes: Vec<Node>,
}

impl Hub {
    // Only direct children of usbip-win2's root hub have the driver's port numbers.
    // Interfaces and physical hubs can advertise the same address and VID/PID.
    pub(crate) fn read() -> Option<Self> {
        let service = windows_sys::core::w!("usbip2_ude");
        let flags = CM_GETIDLIST_FILTER_SERVICE | CM_GETIDLIST_FILTER_PRESENT;
        let mut ids = [0u16; 1024];
        if unsafe { CM_Get_Device_ID_ListW(service, ids.as_mut_ptr(), ids.len() as u32, flags) }
            != CR_SUCCESS
        {
            return None;
        }
        let mut controllers = ids.split(|&c| c == 0).filter(|s| !s.is_empty());
        controllers.next()?;
        if controllers.next().is_some() {
            return None;
        }
        let mut root = 0;
        if unsafe { CM_Locate_DevNodeW(&mut root, ids.as_ptr(), CM_LOCATE_DEVNODE_NORMAL) }
            != CR_SUCCESS
        {
            return None;
        }
        let hubs = children(root)?;
        let [hub] = hubs.as_slice() else { return None };
        let instance = instance_id(*hub)?;
        if !instance.starts_with(r"USB\ROOT_HUB") {
            return None;
        }
        let mut nodes = Vec::new();
        for node in present_devices(*hub)? {
            let mut port = 0u32;
            let mut size = 4;
            let mut status = 0;
            let mut problem = 0;
            if unsafe {
                CM_Get_DevNode_Registry_PropertyW(
                    node,
                    CM_DRP_ADDRESS,
                    null_mut(),
                    (&mut port as *mut u32).cast(),
                    &mut size,
                    0,
                )
            } != CR_SUCCESS
                || size != 4
                || unsafe { CM_Get_DevNode_Status(&mut status, &mut problem, node, 0) }
                    != CR_SUCCESS
            {
                return None;
            }
            nodes.push(Node {
                port,
                instance: instance_id(node)?,
                status,
                problem,
            });
        }
        Some(Self {
            controller: instance_id(root)?,
            instance,
            nodes,
        })
    }

    fn port_node(&self, port: u16) -> Option<&Node> {
        let mut matching = self
            .nodes
            .iter()
            .filter(|node| node.port == u32::from(port));
        let node = matching.next()?;
        matching.next().is_none().then_some(node)
    }

    pub(crate) fn enumeration(&self, port: u16, vid_pid: &str) -> Enumeration {
        self.classify(port, vid_pid, || self.connection_status(port))
    }

    fn classify(
        &self,
        port: u16,
        vid_pid: &str,
        status: impl FnOnce() -> Option<i32>,
    ) -> Enumeration {
        let Some(node) = self.port_node(port) else {
            return if self.nodes.iter().any(|n| n.port == u32::from(port)) {
                Enumeration::Unknown
            } else {
                // A removed devnode can leave USBHUB3 reporting failed enumeration
                // indefinitely. Absence from DIGCF_PRESENT alone cannot distinguish it.
                classify_missing(status())
            };
        };
        let Some((vid, pid)) = vid_pid.split_once(':') else {
            return Enumeration::Unknown;
        };
        let hardware = format!(r"USB\VID_{vid}&PID_{pid}\").to_ascii_uppercase();
        let unknown = node.instance.starts_with(r"USB\VID_0000&PID_0000\");
        if !unknown && !node.instance.starts_with(&hardware) {
            return Enumeration::Unknown;
        }
        if node.status & DN_HAS_PROBLEM != 0 && node.problem != 0 {
            return Enumeration::Failed {
                code: node.problem,
                repairable: node.is_unknown_failure(),
            };
        }
        if !unknown && node.status & (DN_STARTED | DN_HAS_PROBLEM) == DN_STARTED {
            Enumeration::Ready
        } else {
            classify_missing(status())
        }
    }

    fn connection_status(&self, port: u16) -> Option<i32> {
        self.open_interface()?.status(port)
    }

    fn open_interface(&self) -> Option<HubInterface> {
        let id: Vec<_> = self.instance.encode_utf16().chain(Some(0)).collect();
        let mut paths = [0u16; 1024];
        if unsafe {
            CM_Get_Device_Interface_ListW(
                &GUID_DEVINTERFACE_USB_HUB,
                id.as_ptr(),
                paths.as_mut_ptr(),
                paths.len() as u32,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT,
            )
        } != CR_SUCCESS
        {
            return None;
        }
        let mut paths = paths.split(|&ch| ch == 0).filter(|path| !path.is_empty());
        let path = OsString::from_wide(paths.next()?);
        if paths.next().is_some() {
            return None;
        }
        std::fs::OpenOptions::new()
            .access_mode(0)
            .open(path)
            .ok()
            .map(HubInterface)
    }
}

struct HubInterface(std::fs::File);

impl HubInterface {
    fn port_count(&self) -> Option<u16> {
        let mut info = USB_HUB_INFORMATION_EX::default();
        let mut bytes = 0;
        let ok = unsafe {
            DeviceIoControl(
                self.0.as_raw_handle(),
                IOCTL_USB_GET_HUB_INFORMATION_EX,
                std::ptr::null(),
                0,
                std::ptr::addr_of_mut!(info).cast(),
                std::mem::size_of_val(&info) as u32,
                &mut bytes,
                null_mut(),
            )
        };
        let count = info.HighestPortNumber;
        let end = std::mem::offset_of!(USB_HUB_INFORMATION_EX, HighestPortNumber) + 2;
        (ok != 0 && bytes as usize >= end && (1..=255).contains(&count)).then_some(count)
    }

    fn status(&self, port: u16) -> Option<i32> {
        let mut data = [0u8; 1024];
        data[..4].copy_from_slice(&u32::from(port).to_le_bytes());
        let mut bytes = 0;
        let ptr = data.as_mut_ptr().cast();
        let ok = unsafe {
            DeviceIoControl(
                self.0.as_raw_handle(),
                IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX,
                ptr,
                data.len() as u32,
                ptr,
                data.len() as u32,
                &mut bytes,
                null_mut(),
            )
        };
        if ok == 0 {
            return None;
        }
        Self::parse_status(port, data.get(..bytes as usize)?)
    }

    fn parse_status(port: u16, data: &[u8]) -> Option<i32> {
        // USBHUB3 returns an all-zero fixed header (including ConnectionIndex)
        // for an empty virtual port. Populated responses must echo the request.
        const OFFSET: usize =
            std::mem::offset_of!(USB_NODE_CONNECTION_INFORMATION_EX, ConnectionStatus);
        if data.len() == OFFSET + 4 && data.iter().all(|&byte| byte == 0) {
            return Some(NoDeviceConnected);
        }
        if data.len() < OFFSET + 4 || data[..4] != u32::from(port).to_le_bytes() {
            return None;
        }
        Some(i32::from_le_bytes(
            data[OFFSET..OFFSET + 4].try_into().ok()?,
        ))
    }
}

fn classify_missing(status: Option<i32>) -> Enumeration {
    if status == Some(DeviceFailedEnumeration) || status == Some(DeviceGeneralFailure) {
        Enumeration::HubFailure
    } else {
        Enumeration::Pending
    }
}

impl Node {
    fn is_unknown_failure(&self) -> bool {
        self.instance.starts_with(r"USB\VID_0000&PID_0000\")
            && self.status & DN_HAS_PROBLEM != 0
            && self.problem == CM_PROB_FAILED_POST_START
    }
}

// Do not resolve an executable from a caller-controlled PATH after UAC.
fn installed_client() -> Result<PathBuf, String> {
    Ok(system_folder(CSIDL_PROGRAM_FILES)?.join(r"USBip\usbip.exe"))
}

fn system_folder(folder: u32) -> Result<PathBuf, String> {
    let mut path = [0u16; 260];
    if unsafe { SHGetFolderPathW(null_mut(), folder as i32, null_mut(), 0, path.as_mut_ptr()) } != 0
    {
        return Err("无法确定 Windows 系统目录".into());
    }
    let end = path
        .iter()
        .position(|&c| c == 0)
        .filter(|&n| n > 0)
        .ok_or("安装路径无效")?;
    Ok(PathBuf::from(OsString::from_wide(&path[..end])))
}

fn check_persistent(client: &std::path::Path) -> Result<(), String> {
    let output = crate::process::run(client, &["list", "--persistent"], Duration::from_secs(4))?;
    if !crate::ensure_success(output)?.is_empty() {
        return Err("驱动存在持久挂载或状态不明，重启可能自动连接设备，已取消操作".into());
    }
    Ok(())
}

fn check_target(devices: &[AttachedDevice], target: &MountTarget) -> Result<(), String> {
    target
        .current(devices)
        .ok_or("故障挂载已改变，请刷新状态")?;
    if devices.len() != 1 {
        return Err("重启虚拟控制器前，请先手动断开其他远程 USB，保留故障设备".into());
    }
    Ok(())
}

#[derive(Clone, serde::Deserialize, Serialize)]
#[serde(tag = "kind", rename_all = "camelCase")]
pub(crate) enum RepairTarget {
    Mounted { mount: MountTarget },
    Idle { port: u16 },
}

impl RepairTarget {
    fn port(&self) -> u16 {
        match self {
            Self::Mounted { mount } => mount.port,
            Self::Idle { port } => *port,
        }
    }
}

fn repair_hub(client: &std::path::Path, target: &RepairTarget) -> Result<Hub, String> {
    if !(1..=255).contains(&target.port()) {
        return Err("虚拟端口号无效".into());
    }
    check_persistent(client)?;
    let devices = connections::read_ports(client, Duration::from_secs(3))?;
    let hub = Hub::read().ok_or("无法确认 USB/IP 虚拟集线器")?;
    let target = match target {
        RepairTarget::Idle { port } => {
            hub.check_idle(&devices)?;
            if !hub.port_node(*port).is_some_and(Node::is_unknown_failure)
                && classify_missing(hub.connection_status(*port)) != Enumeration::HubFailure
            {
                return Err("端口没有残留枚举故障，已取消重启".into());
            }
            return Ok(hub);
        }
        RepairTarget::Mounted { mount } => {
            mount.validate()?;
            check_target(&devices, mount)?;
            mount
        }
    };
    if !matches!(
        hub.enumeration(target.port, &target.vid_pid),
        Enumeration::HubFailure
            | Enumeration::Failed {
                repairable: true,
                ..
            }
    ) {
        return Err("未确认端口仍有枚举故障，已取消修复".into());
    }
    Ok(hub)
}

impl Hub {
    fn check_controller(&self, controller: &str, hub: &str) -> Result<(), String> {
        if self.controller != controller
            || self.instance != hub
            || !controller.starts_with(r"ROOT\USB\")
        {
            return Err("USB/IP 控制器已变化，已取消重启".into());
        }
        let id: Vec<_> = self.controller.encode_utf16().chain(Some(0)).collect();
        let mut node = 0;
        let mut hardware = [0u16; 512];
        let mut size = std::mem::size_of_val(&hardware) as u32;
        if unsafe { CM_Locate_DevNodeW(&mut node, id.as_ptr(), CM_LOCATE_DEVNODE_NORMAL) }
            != CR_SUCCESS
            || unsafe {
                CM_Get_DevNode_Registry_PropertyW(
                    node,
                    CM_DRP_HARDWAREID,
                    null_mut(),
                    hardware.as_mut_ptr().cast(),
                    &mut size,
                    0,
                )
            } != CR_SUCCESS
            || !hardware
                .split(|&c| c == 0)
                .any(|v| String::from_utf16_lossy(v).eq_ignore_ascii_case(r"ROOT\USBIP_WIN2\UDE"))
        {
            return Err("无法核实 USBip 虚拟控制器硬件标识，已取消操作".into());
        }
        Ok(())
    }

    fn check_idle(&self, mounts: &[AttachedDevice]) -> Result<(), String> {
        if !mounts.is_empty() || self.nodes.iter().any(|n| !n.is_unknown_failure()) {
            return Err("虚拟控制器仍有其他设备或正在使用，已取消重启".into());
        }
        Ok(())
    }
}

// Only invoked by the empty-list diagnostic action, never by the polling loop.
pub(crate) fn idle_failure() -> Result<Option<u16>, String> {
    let client = installed_client()?;
    crate::require_safe_usbip(&client)?;
    let hub = Hub::read().ok_or("无法确认 USB/IP 虚拟集线器")?;
    hub.check_idle(&connections::read_ports(&client, Duration::from_secs(3))?)?;
    if let Some(node) = hub
        .nodes
        .iter()
        .find(|node| node.is_unknown_failure() && (1..=255).contains(&node.port))
    {
        return Ok(Some(node.port as u16));
    }
    let interface = hub.open_interface().ok_or("无法读取虚拟集线器")?;
    let count = interface.port_count().ok_or("无法确定虚拟端口数量")?;
    for port in 1..=count {
        let status = interface
            .status(port)
            .ok_or_else(|| format!("无法确认端口 {port} 的状态"))?;
        if classify_missing(Some(status)) == Enumeration::HubFailure {
            return Ok(Some(port));
        }
    }
    Ok(None)
}

fn recovered(hub: &Hub, port: u16, status: Option<i32>, devices: &[AttachedDevice]) -> bool {
    let mut imports = devices.iter().filter(|d| d.port == port);
    let Some(mount) = imports.next() else {
        return status == Some(NoDeviceConnected)
            && hub.nodes.iter().all(|node| node.port != u32::from(port));
    };
    status == Some(DeviceConnected)
        && imports.next().is_none()
        && hub.classify(port, mount.vid_pid(), || status) == Enumeration::Ready
}

pub(crate) fn repair_elevated(
    target: RepairTarget,
    controller: &str,
    hub_id: &str,
) -> Result<(), String> {
    let client = installed_client()?;
    let pnputil = system_folder(CSIDL_SYSTEM)?.join("pnputil.exe");
    let hub = repair_hub(&client, &target)?;
    hub.check_controller(controller, hub_id)?;
    // UAC can remain open while another USB client changes the mounts.
    if let RepairTarget::Mounted { mount: target } = &target {
        crate::detachment::disconnect_one(
            target,
            |port| {
                crate::ensure_success(crate::run(
                    &client,
                    &["detach", "--port", &port.to_string()],
                )?)
                .map(|_| ())
            },
            |timeout| {
                let devices = connections::read_ports(&client, timeout)?;
                if !devices.is_empty() {
                    check_target(&devices, target)?;
                }
                Ok(devices)
            },
            Duration::from_secs(10),
            Duration::from_millis(200),
        )?;
    }
    check_persistent(&client)?;
    let idle = Hub::read().ok_or("未能确认虚拟控制器空闲，已取消重启")?;
    idle.check_controller(controller, hub_id)?;
    idle.check_idle(&connections::read_ports(&client, Duration::from_secs(3))?)?;
    // Use only the instance resolved from usbip2_ude, never a task-provided
    // device path, class, physical controller, wildcard or restart-all command.
    let result = crate::run(&pnputil, &["/restart-device", &idle.controller])?;
    if result.status.code() == Some(3010) {
        return Err("Windows 要求重启电脑才能恢复虚拟控制器，请先保存工作".into());
    }
    crate::ensure_success(result).map_err(|e| format!("虚拟控制器重启失败，{e}"))?;
    let deadline = Instant::now() + Duration::from_secs(20);
    while Instant::now() < deadline {
        if let Some(current) = Hub::read() {
            let status = current.connection_status(target.port());
            if current.controller == controller
                && connections::read_ports(&client, Duration::from_secs(2))
                    .is_ok_and(|devices| recovered(&current, target.port(), status, &devices))
            {
                return Ok(());
            }
        }
        std::thread::sleep(Duration::from_millis(250));
    }
    Err("已请求重启，但尚未确认端口恢复。请刷新连接状态，若仍报错，可在断开后检查虚拟控制器".into())
}

pub(crate) fn repair(target: RepairTarget) -> Result<Vec<AttachedDevice>, String> {
    let client = installed_client()?;
    crate::require_safe_usbip(&client)?;
    let hub = repair_hub(&client, &target)?;
    hub.check_controller(&hub.controller, &hub.instance)?;
    crate::elevation::execute(crate::elevation::PrivilegedTask::UsbPortRepair {
        target,
        controller: hub.controller,
        hub: hub.instance,
    })?;
    connections::list()
}

fn instance_id(node: u32) -> Option<String> {
    let mut id = [0u16; 512];
    if unsafe { CM_Get_Device_IDW(node, id.as_mut_ptr(), id.len() as u32, 0) } != CR_SUCCESS {
        return None;
    }
    Some(
        String::from_utf16(&id[..id.iter().position(|&v| v == 0)?])
            .ok()?
            .to_ascii_uppercase(),
    )
}

// A removed USB devnode can remain in the hub's bus relations until the
// controller next starts. Use the present device set, then check its parent.
fn present_devices(hub: u32) -> Option<Vec<u32>> {
    let set = unsafe {
        SetupDiGetClassDevsW(
            std::ptr::null(),
            windows_sys::core::w!("USB"),
            null_mut(),
            DIGCF_PRESENT | DIGCF_ALLCLASSES,
        )
    };
    if set == -1 {
        return None;
    }
    let mut nodes = Vec::new();
    let mut info = SP_DEVINFO_DATA {
        cbSize: std::mem::size_of::<SP_DEVINFO_DATA>() as u32,
        ..Default::default()
    };
    let mut index = 0;
    let result = loop {
        if unsafe { SetupDiEnumDeviceInfo(set, index, &mut info) } == 0 {
            break (unsafe { GetLastError() } == ERROR_NO_MORE_ITEMS).then_some(nodes);
        }
        let mut parent = 0;
        if unsafe { CM_Get_Parent(&mut parent, info.DevInst, 0) } == CR_SUCCESS && parent == hub {
            nodes.push(info.DevInst);
        }
        index += 1;
    };
    unsafe {
        SetupDiDestroyDeviceInfoList(set);
    }
    result
}

fn children(node: u32) -> Option<Vec<u32>> {
    let mut children = Vec::new();
    let mut child = 0;
    let mut result = unsafe { CM_Get_Child(&mut child, node, 0) };
    while result == CR_SUCCESS {
        if children.len() >= 255 || children.contains(&child) {
            return None;
        }
        children.push(child);
        let current = child;
        result = unsafe { CM_Get_Sibling(&mut child, current, 0) };
    }
    (result == CR_NO_SUCH_DEVNODE).then_some(children)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn root_port_matches_only_its_own_started_device() {
        let mut hub = Hub {
            controller: String::new(),
            instance: String::new(),
            nodes: vec![
                Node {
                    port: 1,
                    instance: r"USB\VID_0000&PID_0000\A".into(),
                    status: DN_HAS_PROBLEM,
                    problem: 43,
                },
                Node {
                    port: 2,
                    instance: r"USB\VID_18D1&PID_4EE7\B".into(),
                    status: DN_STARTED,
                    problem: 0,
                },
            ],
        };
        assert_eq!(
            hub.enumeration(1, "18d1:4ee7"),
            Enumeration::Failed {
                code: 43,
                repairable: true
            }
        );
        assert_eq!(hub.enumeration(2, "18d1:4ee7"), Enumeration::Ready);
        assert_eq!(hub.enumeration(2, "1234:abcd"), Enumeration::Unknown);
        assert_eq!(hub.enumeration(3, "18d1:4ee7"), Enumeration::Pending);
        hub.nodes[0].port = 2;
        assert_eq!(hub.enumeration(2, "18d1:4ee7"), Enumeration::Unknown);
    }

    #[test]
    fn missing_devnode_does_not_hide_hub_enumeration_failure() {
        use windows_sys::Win32::Devices::Usb::{DeviceConnected, DeviceEnumerating};
        let hub = Hub {
            controller: String::new(),
            instance: String::new(),
            nodes: vec![],
        };
        for failure in [DeviceFailedEnumeration, DeviceGeneralFailure] {
            assert_eq!(
                hub.classify(1, "18d1:4ee7", || Some(failure)),
                Enumeration::HubFailure
            );
        }
        for status in [
            None,
            Some(DeviceEnumerating),
            Some(NoDeviceConnected),
            Some(DeviceConnected),
        ] {
            assert_eq!(
                hub.classify(1, "18d1:4ee7", || status),
                Enumeration::Pending
            );
        }
    }

    #[test]
    fn restart_refuses_other_mounts_reused_ports_and_live_children() {
        let mut hub = Hub {
            controller: String::new(),
            instance: String::new(),
            nodes: vec![],
        };
        let mut devices = connections::parse("Port 01: device in use at High Speed\n Phone (18d1:4ee7)\n -> usbip://10.0.0.2:3240/99-1\nPort 02: device in use at High Speed\n Phone (18d1:4ee7)\n -> usbip://10.0.0.3:3240/99-1\n").unwrap();
        let mut target = MountTarget {
            host: "10.0.0.2".into(),
            bus_id: "99-1".into(),
            vid_pid: "18d1:4ee7".into(),
            port: 1,
        };
        assert!(check_target(&devices, &target).is_err());
        devices.pop();
        assert!(check_target(&devices, &target).is_ok());
        target.host = "10.0.0.3".into();
        assert!(check_target(&devices, &target).is_err());
        assert!(hub.check_idle(&devices).is_err());
        assert!(hub.check_idle(&[]).is_ok());
        hub.nodes.push(Node {
            port: 2,
            instance: r"USB\VID_18D1&PID_4EE7\B".into(),
            status: DN_STARTED,
            problem: 0,
        });
        assert!(hub.check_idle(&[]).is_err());
    }

    #[test]
    fn idle_hub_returns_zeroed_header_but_mismatched_live_ports_are_rejected() {
        let mut header = [0u8; 35];
        assert_eq!(
            HubInterface::parse_status(3, &header),
            Some(NoDeviceConnected)
        );
        assert_eq!(HubInterface::parse_status(3, &header[..34]), None);
        header[31] = 2;
        assert_eq!(HubInterface::parse_status(3, &header), None);
        header[0] = 3;
        assert_eq!(
            HubInterface::parse_status(3, &header),
            Some(DeviceFailedEnumeration)
        );
        assert_eq!(HubInterface::parse_status(1, &header), None);
    }

    #[test]
    fn restart_must_confirm_a_clear_port_or_a_new_working_device() {
        let mut hub = Hub {
            controller: String::new(),
            instance: String::new(),
            nodes: vec![],
        };
        let devices = connections::parse("Port 01: device in use at High Speed\n Phone (18d1:4ee7)\n -> usbip://10.0.0.2:3240/99-1\n").unwrap();
        assert!(!recovered(&hub, 1, Some(DeviceFailedEnumeration), &[]));
        assert!(!recovered(&hub, 1, None, &[]));
        assert!(recovered(&hub, 1, Some(NoDeviceConnected), &[]));
        assert!(!recovered(&hub, 1, Some(DeviceConnected), &devices));
        hub.nodes.push(Node {
            port: 1,
            instance: r"USB\VID_18D1&PID_4EE7\A".into(),
            status: DN_STARTED,
            problem: 0,
        });
        assert!(!recovered(&hub, 1, Some(NoDeviceConnected), &[]));
        assert!(recovered(&hub, 1, Some(DeviceConnected), &devices));
        hub.nodes[0].status = DN_HAS_PROBLEM;
        assert!(!recovered(&hub, 1, Some(DeviceConnected), &devices));
    }

    #[test]
    #[ignore = "read-only inspection of the installed usbip-win2 hub"]
    fn inspect_current_ports() {
        let hub = Hub::read().expect("usbip-win2 root hub");
        for node in &hub.nodes {
            println!("PnP port {}: problem {}", node.port, node.problem);
        }
        assert!(installed_client().unwrap().is_file());
        let devices = crate::connections::list().unwrap();
        let interface = hub.open_interface().expect("USB hub device interface");
        let count = interface.port_count().expect("USB port count");
        println!("Mounted devices: {}, ports: {}", devices.len(), count);
        for port in 1..=count {
            let status = interface.status(port).expect("port status");
            if port <= 3 || status != NoDeviceConnected {
                println!(
                    "Hub port {port}: {status}, confirmed: {}",
                    recovered(&hub, port, Some(status), &devices)
                );
            }
        }
        for device in devices {
            println!("Port {}: {:?}", device.port, device.enumeration);
            assert_ne!(device.enumeration, Enumeration::Unknown);
        }
    }
}
