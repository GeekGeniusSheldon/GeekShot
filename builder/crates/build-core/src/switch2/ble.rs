//! The Switch 2 Pro Controller over Bluetooth LE ([`super`]'s second link, Windows).
//!
//! Over the air the controller is no HID device: it is a Bluetooth LE peripheral with a GATT service of Nintendo's own,
//! so Windows never makes it a gamepad, and pairing it in Windows' settings does nothing for it. The builder finds it by
//! its advertisement (Nintendo's company id, its product id, and the host it is paired with), connects to it, pairs it
//! with this PC the controller's own way (four commands that give it this PC's address and a link key; from then on any
//! button wakes it and it calls this PC), and speaks the same commands as over USB on the service's command
//! characteristic, byte 2 saying Bluetooth. Its input reports come as notifications, the USB report without its ID;
//! its rumble frames go to a characteristic of their own. As the community documented the protocol
//! (github.com/ndeadly/switch2_controller_research; the GATT UUIDs, the start-up and the pairing as
//! github.com/uayten/JoyShockLibrary4Unreal uses them, measured on a Pro Controller).
//!
//! A controller paired with another host (a Switch 2 in the same room) is left alone: it advertises too when a button
//! is pressed, and taking it would take it from that console. Holding its SYNC button clears its host, and then it is
//! taken and paired here.
//!
//! This module's core is the protocol, tested on canned bytes: the advertisement read, which controller is taken, the
//! commands, an answer told from an acknowledgement, the pairing, a report and the rumble. Its device is [`os`].

/// Nintendo's company id in an advertisement's manufacturer data.
pub const COMPANY: u16 = 0x0553;

/// A Switch 2 controller's advertisement: Nintendo's manufacturer data read.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Advert {
    /// Its vendor id (Nintendo's, [`super::VID`]).
    pub vendor: u16,
    /// Its product id ([`super::PID_PRO`] the Pro Controller).
    pub product: u16,
    /// The Bluetooth address of the host it is paired with, 0 when it is pairing (its SYNC button held).
    pub host: u64,
}

/// Nintendo's manufacturer data (company [`COMPANY`]) as a controller's advertisement: the vendor id at 3, the
/// product id at 5, the paired host's address at 10 (6 bytes, low first, as Windows gives an address). `None` when it
/// is too short to say.
#[must_use]
pub fn advert(data: &[u8]) -> Option<Advert> {
    if data.len() < 7 {
        return None;
    }
    let mut host = [0u8; 8];
    if data.len() >= 16 {
        host[..6].copy_from_slice(&data[10..16]);
    }
    Some(Advert {
        vendor: u16::from_le_bytes([data[3], data[4]]),
        product: u16::from_le_bytes([data[5], data[6]]),
        host: u64::from_le_bytes(host),
    })
}

/// What the builder does with a controller it hears advertising ([`take`]).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Take {
    /// Nothing: not a Switch 2 Pro Controller.
    No,
    /// Leave it: it is paired with that other host.
    Elsewhere(u64),
    /// Connect and pair it with this PC: it is pairing (SYNC held).
    Pair,
    /// Connect: it is paired with this PC.
    Ours,
}

/// What to do with `a`, this PC's Bluetooth address `host` (0 when unknown: then a paired controller is taken).
#[must_use]
pub fn take(a: &Advert, host: u64) -> Take {
    if a.vendor != super::VID || a.product != super::PID_PRO {
        return Take::No;
    }
    match a.host {
        0 => Take::Pair,
        h if host != 0 && h != host => Take::Elsewhere(h),
        _ => Take::Ours,
    }
}

/// Command `id`, subcommand `sub` over Bluetooth: USB's header with 1 at byte 2 (0 there sends the controller looking
/// for a Bluetooth host instead of answering), then `data`.
#[must_use]
pub fn cmd(id: u8, sub: u8, data: &[u8]) -> Vec<u8> {
    let mut c = vec![id, 0x91, 0x01, sub, 0x00, data.len() as u8, 0x00, 0x00];
    c.extend_from_slice(data);
    c
}

/// The controller started over Bluetooth (as measured on a Pro Controller: its features with the motion sensor, its
/// rumble, the report's format, then output and the first player's light).
#[must_use]
pub fn start() -> Vec<Vec<u8>> {
    vec![
        cmd(0x03, 0x0d, &[0x01, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff]),
        cmd(0x07, 0x01, &[]),
        cmd(0x16, 0x01, &[]),
        cmd(0x15, 0x03, &[0x00]),
        cmd(0x0c, 0x02, &[0x94, 0x00, 0x00, 0x00]),
        cmd(0x11, 0x03, &[]),
        cmd(
            0x0a,
            0x08,
            &[
                0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x35, 0x00, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x00, 0x00, 0x00,
            ],
        ),
        cmd(0x0c, 0x04, &[0x94, 0x00, 0x00, 0x00]),
        cmd(0x03, 0x0a, &[0x09, 0x00, 0x00, 0x00]),
        cmd(0x10, 0x01, &[]),
        cmd(0x01, 0x0c, &[]),
        cmd(0x09, 0x07, &[0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00]),
    ]
}

/// The controller paired with the host at `host`: its address (twice), the two halves of a link key, then the
/// commit (command 0x15). The key is a fixed one: the controller keeps what it is given to know this host again.
#[must_use]
pub fn bond(host: u64) -> [Vec<u8>; 4] {
    let mut address = [0u8; 14];
    address[1] = 0x02;
    let b = host.to_le_bytes();
    address[2..8].copy_from_slice(&b[..6]);
    address[8..14].copy_from_slice(&b[..6]);
    const KEY_1: [u8; 17] =
        [0x00, 0xea, 0xbd, 0x47, 0x13, 0x89, 0x35, 0x42, 0xc6, 0x79, 0xee, 0x07, 0xf2, 0x53, 0x2c, 0x6c, 0x31];
    const KEY_2: [u8; 17] =
        [0x00, 0x40, 0xb0, 0x8a, 0x5f, 0xcd, 0x1f, 0x9b, 0x41, 0x12, 0x5c, 0xac, 0xc6, 0x3f, 0x38, 0xa0, 0x73];
    [cmd(0x15, 0x01, &address), cmd(0x15, 0x04, &KEY_1), cmd(0x15, 0x02, &KEY_2), cmd(0x15, 0x03, &[0x00])]
}

/// Whether `inp`, a notification of the command characteristic, answers command `out`: `None` not (another command's,
/// or the 8-byte acknowledgement when at least `want` bytes are wanted, as a flash block's data follows its
/// acknowledgement); `Some(true)` taken (status 1 at byte 1); `Some(false)` refused.
#[must_use]
pub fn answer(out: &[u8], inp: &[u8], want: usize) -> Option<bool> {
    if out.is_empty() || inp.len() < 2 || inp[0] != out[0] {
        return None;
    }
    if inp[1] != 0x01 {
        return Some(false);
    }
    (inp.len() >= want.max(8)).then_some(true)
}

/// An input notification as the USB report [`super::report`] reads: the report's ID before it (the notification has
/// none), so every field sits where it does over USB.
#[must_use]
pub fn report(body: &[u8]) -> Vec<u8> {
    let mut d = Vec::with_capacity(body.len() + 1);
    d.push(0x09);
    d.extend_from_slice(body);
    d
}

/// The rumble's USB output report (0x02: [`super::rumble_report`]'s, or the game's own, [`super::game_report`]) as the
/// vibration characteristic takes it: a zero, then the two motors' 16 bytes each. `None` for another report.
#[must_use]
pub fn vibration(usb: &[u8]) -> Option<[u8; 33]> {
    if usb.len() < 33 || usb[0] != 0x02 {
        return None;
    }
    let mut v = [0u8; 33];
    v[1..].copy_from_slice(&usb[1..33]);
    Some(v)
}

/// The Windows link: the advertisements watched, a controller connected over its GATT service (WinRT).
#[cfg(windows)]
pub mod os {
    use super::super::{Fail, Pipe};
    use std::collections::VecDeque;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::mpsc::SyncSender;
    use std::sync::{Arc, Condvar, Mutex, PoisonError};
    use std::time::Duration;
    use windows::Devices::Bluetooth::Advertisement::{
        BluetoothLEAdvertisementReceivedEventArgs, BluetoothLEAdvertisementWatcher,
        BluetoothLEAdvertisementWatcherStatus, BluetoothLEScanningMode,
    };
    use windows::Devices::Bluetooth::GenericAttributeProfile::{
        GattCharacteristic, GattClientCharacteristicConfigurationDescriptorValue, GattCommunicationStatus,
        GattDeviceService, GattSession, GattValueChangedEventArgs, GattWriteOption,
    };
    use windows::Devices::Bluetooth::{
        BluetoothAdapter, BluetoothCacheMode, BluetoothConnectionStatus, BluetoothLEDevice,
        BluetoothLEPreferredConnectionParameters, BluetoothLEPreferredConnectionParametersRequest,
    };
    use windows::Foundation::TypedEventHandler;
    use windows::Storage::Streams::{DataReader, DataWriter, IBuffer};
    use windows::core::{GUID, Ref};

    /// The controllers' GATT service, and its characteristics: input reports, commands, their answers, the Pro
    /// Controller's vibration.
    const SERVICE: GUID = GUID::from_u128(0xab7de9be_89fe_49ad_828f_118f09df7fd0);
    const INPUT: GUID = GUID::from_u128(0xab7de9be_89fe_49ad_828f_118f09df7fd2);
    const COMMAND: GUID = GUID::from_u128(0x649d4ac9_8eb7_4e6c_af44_1ea54fe5f005);
    const ANSWER: GUID = GUID::from_u128(0xc765a961_d9d8_4d36_a20a_5315b111836a);
    const VIBRATION: GUID = GUID::from_u128(0xcc483f51_9258_427d_a939_630c31f72b05);

    fn bytes(b: &IBuffer) -> windows::core::Result<Vec<u8>> {
        let mut v = vec![0u8; b.Length()? as usize];
        if !v.is_empty() {
            DataReader::FromBuffer(b)?.ReadBytes(&mut v)?;
        }
        Ok(v)
    }

    fn buffer(d: &[u8]) -> windows::core::Result<IBuffer> {
        let w = DataWriter::new()?;
        w.WriteBytes(d)?;
        w.DetachBuffer()
    }

    /// This PC's Bluetooth LE adapter's address, `None` when it has none.
    pub fn adapter() -> Option<u64> {
        let a = BluetoothAdapter::GetDefaultAsync().ok()?.join().ok()?;
        (a.IsLowEnergySupported().ok()? && a.BluetoothAddress().is_ok()).then(|| a.BluetoothAddress().unwrap_or(0))
    }

    /// The advertisements of Switch 2 controllers, each sent as (its address, [`super::Advert`]) while this lives.
    pub struct Watch(BluetoothLEAdvertisementWatcher);

    impl Watch {
        /// Watching, actively (the manufacturer data can be in the scan response). An advertisement that finds `tx`
        /// full is dropped: the next one says the same.
        pub fn start(tx: SyncSender<(u64, super::Advert)>) -> windows::core::Result<Self> {
            let w = BluetoothLEAdvertisementWatcher::new()?;
            w.SetScanningMode(BluetoothLEScanningMode::Active)?;
            let tx = Mutex::new(tx);
            w.Received(&TypedEventHandler::new(
                move |_: Ref<BluetoothLEAdvertisementWatcher>, args: Ref<BluetoothLEAdvertisementReceivedEventArgs>| {
                    let Some(args) = args.as_ref() else { return Ok(()) };
                    let address = args.BluetoothAddress()?;
                    for section in args.Advertisement()?.ManufacturerData()? {
                        if section.CompanyId()? != super::COMPANY {
                            continue;
                        }
                        if let Some(a) = super::advert(&bytes(&section.Data()?)?) {
                            let _ = tx.lock().unwrap_or_else(PoisonError::into_inner).try_send((address, a));
                        }
                    }
                    Ok(())
                },
            ))?;
            w.Start()?;
            Ok(Self(w))
        }

        /// Whether it still watches (the radio stops a watcher when it is switched off).
        pub fn alive(&self) -> bool {
            self.0.Status().is_ok_and(|s| s == BluetoothLEAdvertisementWatcherStatus::Started)
        }
    }

    impl Drop for Watch {
        fn drop(&mut self) {
            let _ = self.0.Stop();
        }
    }

    /// What the radio's threads hand the builder's: the command answers, the input reports, whether it is connected.
    #[derive(Default)]
    struct Queues {
        answers: Mutex<VecDeque<Vec<u8>>>,
        answered: Condvar,
        reports: Mutex<VecDeque<Vec<u8>>>,
        reported: Condvar,
        down: AtomicBool,
    }

    impl Queues {
        fn push(&self, q: &Mutex<VecDeque<Vec<u8>>>, cv: &Condvar, v: Vec<u8>, most: usize) {
            let mut q = q.lock().unwrap_or_else(PoisonError::into_inner);
            if q.len() >= most {
                q.pop_front(); // (an old report or a stale answer is worth less than a new one)
            }
            q.push_back(v);
            cv.notify_all();
        }
        fn pop(&self, q: &Mutex<VecDeque<Vec<u8>>>, cv: &Condvar, wait: Duration) -> Result<Vec<u8>, Fail> {
            let g = q.lock().unwrap_or_else(PoisonError::into_inner);
            let (mut g, _) = cv
                .wait_timeout_while(g, wait, |q| q.is_empty() && !self.down.load(Ordering::Relaxed))
                .unwrap_or_else(PoisonError::into_inner);
            match g.pop_front() {
                Some(v) => Ok(v),
                None if self.down.load(Ordering::Relaxed) => Err(Fail::Broken),
                None => Err(Fail::Timeout),
            }
        }
        fn disconnect(&self) {
            self.down.store(true, Ordering::Relaxed);
            let _a = self.answers.lock().unwrap_or_else(PoisonError::into_inner);
            self.answered.notify_all();
            drop(_a);
            let _r = self.reports.lock().unwrap_or_else(PoisonError::into_inner);
            self.reported.notify_all();
        }
    }

    /// A controller connected: its GATT session held up, its characteristics, its notifications queued.
    pub struct Link {
        device: BluetoothLEDevice,
        session: GattSession,
        service: GattDeviceService,
        /// (the short connection interval asked for, in force while this is held)
        interval: Option<BluetoothLEPreferredConnectionParametersRequest>,
        input: GattCharacteristic,
        command: GattCharacteristic,
        answer: GattCharacteristic,
        vibration: Option<GattCharacteristic>,
        tokens: [i64; 3],
        q: Arc<Queues>,
        /// (one command and its answer at a time: the answers carry no request id)
        lock: Mutex<()>,
    }

    /// Why a connection was not made.
    fn fail(what: &str) -> windows::core::Error {
        windows::core::Error::new(windows::core::HRESULT(0x8000_4005_u32 as i32), what)
    }

    impl Link {
        /// The controller at `address` connected: its session held up first, then its service (looked up afresh, the
        /// controller having likely been another host's since, three tries), the short connection interval asked
        /// for (7.5 ms: Windows' default for a device it knows nothing of is tens of milliseconds a report), the
        /// answers and the reports subscribed to.
        pub fn connect(address: u64) -> windows::core::Result<Self> {
            let device = BluetoothLEDevice::FromBluetoothAddressAsync(address)?.join()?;
            let session = GattSession::FromDeviceIdAsync(&device.BluetoothDeviceId()?)?.join()?;
            session.SetMaintainConnection(true)?;
            let mut service = None;
            for attempt in 0..3 {
                if attempt > 0 {
                    std::thread::sleep(Duration::from_millis(500));
                }
                let mode = if attempt < 2 { BluetoothCacheMode::Uncached } else { BluetoothCacheMode::Cached };
                let r = device.GetGattServicesForUuidWithCacheModeAsync(SERVICE, mode)?.join()?;
                if r.Status()? == GattCommunicationStatus::Success && r.Services()?.Size()? > 0 {
                    service = Some(r.Services()?.GetAt(0)?);
                    break;
                }
            }
            let Some(service) = service else {
                let _ = session.Close();
                let _ = device.Close();
                return Err(fail("it shows no Switch 2 service"));
            };
            let interval = BluetoothLEPreferredConnectionParameters::ThroughputOptimized()
                .and_then(|p| device.RequestPreferredConnectionParameters(&p))
                .ok();
            let find = |id: GUID| -> Option<GattCharacteristic> {
                let r = service.GetCharacteristicsForUuidWithCacheModeAsync(id, BluetoothCacheMode::Uncached).ok()?;
                let r = r.join().ok()?;
                (r.Status().ok()? == GattCommunicationStatus::Success)
                    .then(|| r.Characteristics().ok()?.GetAt(0).ok())?
            };
            let (Some(input), Some(command), Some(answer)) = (find(INPUT), find(COMMAND), find(ANSWER)) else {
                let _ = service.Close();
                let _ = session.Close();
                let _ = device.Close();
                return Err(fail("one of the Switch 2 service's characteristics is missing"));
            };
            let vibration = find(VIBRATION);
            let q = Arc::new(Queues::default());
            let mut link = Self {
                device,
                session,
                service,
                interval,
                input,
                command,
                answer,
                vibration,
                tokens: [0; 3],
                q: q.clone(),
                lock: Mutex::new(()),
            };
            let qd = q.clone();
            link.tokens[0] = link.device.ConnectionStatusChanged(&TypedEventHandler::new(
                move |d: Ref<BluetoothLEDevice>, _: Ref<windows::core::IInspectable>| {
                    if d.as_ref().is_some_and(|d| d.ConnectionStatus() == Ok(BluetoothConnectionStatus::Disconnected)) {
                        qd.disconnect();
                    }
                    Ok(())
                },
            ))?;
            let qa = q.clone();
            link.tokens[1] = link.answer.ValueChanged(&TypedEventHandler::new(
                move |_: Ref<GattCharacteristic>, a: Ref<GattValueChangedEventArgs>| {
                    if let Some(a) = a.as_ref() {
                        qa.push(&qa.answers, &qa.answered, bytes(&a.CharacteristicValue()?)?, 8);
                    }
                    Ok(())
                },
            ))?;
            let qr = q;
            link.tokens[2] = link.input.ValueChanged(&TypedEventHandler::new(
                move |_: Ref<GattCharacteristic>, a: Ref<GattValueChangedEventArgs>| {
                    if let Some(a) = a.as_ref() {
                        let v = bytes(&a.CharacteristicValue()?)?;
                        if !v.is_empty() {
                            qr.push(&qr.reports, &qr.reported, v, 32);
                        }
                    }
                    Ok(())
                },
            ))?;
            // (the answers first: the start-up's commands are answered there)
            for c in [&link.answer, &link.input] {
                let s = c
                    .WriteClientCharacteristicConfigurationDescriptorAsync(
                        GattClientCharacteristicConfigurationDescriptorValue::Notify,
                    )?
                    .join()?;
                if s != GattCommunicationStatus::Success {
                    return Err(fail("it refused a subscription"));
                }
            }
            Ok(link)
        }

        /// Whether the short connection interval was granted (asked for, at least).
        #[must_use]
        pub fn fast(&self) -> bool {
            self.interval.is_some()
        }

        /// Whether the link dropped.
        #[must_use]
        pub fn down(&self) -> bool {
            self.q.down.load(Ordering::Relaxed)
        }

        /// The next input report (the notification's bytes), waiting `wait` at most: `Err(Broken)` once the link is
        /// gone.
        pub fn next_report(&self, wait: Duration) -> Result<Vec<u8>, Fail> {
            self.q.pop(&self.q.reports, &self.q.reported, wait)
        }

        /// A command of the builder's own and its answer, as [`super::super::command`], one at a time.
        pub fn command(&self, out: &[u8]) -> Result<usize, Fail> {
            let _l = self.lock.lock().unwrap_or_else(PoisonError::into_inner);
            let mut back = [0u8; 0x60];
            super::super::command(self, out, &mut back)
        }

        /// A rumble's USB output report written to the vibration characteristic ([`super::vibration`]), without a
        /// response and not waited for: one is due every 12 ms, and waiting would hold up the reports sharing the link.
        pub fn vibrate(&self, usb: &[u8]) -> bool {
            let (Some(v), Some(d)) = (&self.vibration, super::vibration(usb)) else { return false };
            !self.down()
                && buffer(&d)
                    .and_then(|b| v.WriteValueWithOptionAsync(&b, GattWriteOption::WriteWithoutResponse))
                    .is_ok()
        }

        /// The calls under the command lock: the start-up, the pairing, the calibration (`f`).
        pub fn locked<T>(&self, f: impl FnOnce(&Self) -> T) -> T {
            let _l = self.lock.lock().unwrap_or_else(PoisonError::into_inner);
            f(self)
        }
    }

    impl Pipe for Link {
        fn write(&self, out: &[u8]) -> bool {
            if self.down() {
                return false;
            }
            // (an answer still queued is an earlier command's, come after its wait: never this one's)
            self.q.answers.lock().unwrap_or_else(PoisonError::into_inner).clear();
            buffer(out)
                .and_then(|b| self.command.WriteValueAsync(&b))
                .and_then(|w| w.join())
                .is_ok_and(|s| s == GattCommunicationStatus::Success)
        }
        fn read(&self, buf: &mut [u8]) -> Result<usize, Fail> {
            let v = self.q.pop(&self.q.answers, &self.q.answered, Duration::from_millis(500))?;
            let n = v.len().min(buf.len());
            buf[..n].copy_from_slice(&v[..n]);
            Ok(n)
        }
        fn bluetooth(&self) -> bool {
            true
        }
    }

    impl Drop for Link {
        fn drop(&mut self) {
            // (the handlers first, so no notification comes during the rest; then everything the OS holds for the
            // link closed: a service left open fails every later connection to it, in any process)
            let _ = self.device.RemoveConnectionStatusChanged(self.tokens[0]);
            let _ = self.answer.RemoveValueChanged(self.tokens[1]);
            let _ = self.input.RemoveValueChanged(self.tokens[2]);
            self.q.disconnect();
            if let Some(i) = self.interval.take() {
                let _ = i.Close();
            }
            let _ = self.service.Close();
            let _ = self.session.SetMaintainConnection(false);
            let _ = self.session.Close();
            let _ = self.device.Close();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Nintendo's manufacturer data as a Pro Controller advertises: the product, then the host it is paired with.
    fn data(product: u16, host: u64) -> Vec<u8> {
        let mut d = vec![0x01, 0x00, 0x03, 0x7e, 0x05];
        d.extend_from_slice(&product.to_le_bytes());
        d.extend_from_slice(&[0x00, 0x00, 0x00]);
        d.extend_from_slice(&host.to_le_bytes()[..6]);
        d.extend_from_slice(&[0x00; 8]);
        d
    }

    #[test]
    fn a_pro_controller_pairing_or_paired_here_is_taken_and_one_paired_elsewhere_is_left() {
        let here = 0x0011_2233_4455;
        let a = advert(&data(0x2069, 0)).unwrap();
        assert_eq!((a.vendor, a.product, a.host), (0x057e, 0x2069, 0));
        assert_eq!(take(&a, here), Take::Pair, "SYNC held: paired here");
        assert_eq!(take(&advert(&data(0x2069, here)).unwrap(), here), Take::Ours);
        let console = 0x0099_8877_6655;
        assert_eq!(take(&advert(&data(0x2069, console)).unwrap(), here), Take::Elsewhere(console));
        assert_eq!(take(&advert(&data(0x2069, console)).unwrap(), 0), Take::Ours, "this PC's address unknown");
        assert_eq!(take(&advert(&data(0x2066, 0)).unwrap(), here), Take::No, "a Joy-Con 2");
        assert_eq!(advert(&[0x01, 0x00, 0x03, 0x7e, 0x05, 0x69]), None, "too short to say");
        assert_eq!(advert(&data(0x2069, here)[..12]).map(|a| a.host), Some(0), "no host in it");
    }

    #[test]
    fn a_command_over_bluetooth_says_so_and_its_answer_is_told_from_its_acknowledgement() {
        assert_eq!(cmd(0x09, 0x07, &[1, 0]), [0x09, 0x91, 0x01, 0x07, 0x00, 0x02, 0x00, 0x00, 1, 0]);
        assert!(start().iter().all(|c| c[1] == 0x91 && c[2] == 0x01 && usize::from(c[5]) == c.len() - 8));
        let out = cmd(0x02, 0x04, &[0x40, 0x7e, 0, 0, 0, 0x30, 0x01, 0]);
        let ack = [0x02, 0x01, 0x01, 0x04, 0, 0, 0, 0];
        assert_eq!(answer(&out, &ack, 0), Some(true), "an acknowledgement answers a command");
        assert_eq!(answer(&out, &ack, 0x50), None, "but not a read, whose data follows");
        assert_eq!(answer(&out, &[0x02, 0x01, 0, 0, 0, 0, 0, 0, 0x40].repeat(9), 0x50), Some(true));
        assert_eq!(answer(&out, &[0x02, 0x03, 0, 0, 0, 0, 0, 0], 0), Some(false), "refused");
        assert_eq!(answer(&out, &[0x09, 0x01, 0, 0, 0, 0, 0, 0], 0), None, "another command's");
    }

    #[test]
    fn a_controller_is_paired_with_this_pc_s_address() {
        let b = bond(0x0011_2233_4455);
        assert_eq!(b.iter().map(|c| (c[0], c[3])).collect::<Vec<_>>(), [(0x15, 1), (0x15, 4), (0x15, 2), (0x15, 3)]);
        assert_eq!(b[0][8..], [0x00, 0x02, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00]);
        assert!(b.iter().all(|c| c[2] == 0x01 && usize::from(c[5]) == c.len() - 8));
    }

    #[test]
    fn the_rumble_report_goes_to_the_vibration_characteristic_behind_a_zero() {
        let usb = super::super::rumble_report(0x8000, 0x8000, 5, 64);
        let v = vibration(&usb).unwrap();
        assert_eq!(v[0], 0);
        assert_eq!(v[1..], usb[1..33], "both motors' blocks");
        assert_eq!(v[1], 0x55);
        assert_eq!(vibration(&[0x09; 64]), None);
    }
}
