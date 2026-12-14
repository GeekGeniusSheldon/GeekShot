//! A 7z's counts read before `sevenz-rust2` reads its header. The reader makes room for as many files, folders and
//! streams as the header says before it reads them (up to one for each byte of the header, and a packed header may
//! unpack to the reader's whole memory limit): a few bytes of a crafted archive would cost gigabytes before our own
//! check of its entries. The header is walked here up to its file count, nothing of it kept but a word for each folder,
//! and refused when a count is past the most a mod may have.
//!
//! A header packed (LZMA, as 7-Zip writes it) is unpacked by the reader itself: the archive is handed to it again with
//! the packed header made the one file of a plain header, and that file's bytes are walked as they unpack.

use std::io::{self, Read, Seek, SeekFrom};

use sevenz_rust2::{ArchiveReader, Password};

/// Why the counts refuse an archive.
pub(super) enum Refused {
    /// A count past the most a mod may have.
    TooMany,
    /// A header the walk cannot read (the reader would refuse it too).
    Broken(String),
    /// The reader's own error, unpacking a packed header (a password, a method it lacks).
    Reader(sevenz_rust2::Error),
}

impl From<io::Error> for Refused {
    fn from(e: io::Error) -> Self {
        Refused::Broken(e.to_string())
    }
}

fn broken(why: &str) -> Refused {
    Refused::Broken(why.to_owned())
}

const SIGNATURE: &[u8; 6] = b"7z\xbc\xaf\x27\x1c";
const START: u64 = 32;
const K_END: u8 = 0x00;
const K_HEADER: u8 = 0x01;
const K_ARCHIVE_PROPERTIES: u8 = 0x02;
const K_MAIN_STREAMS_INFO: u8 = 0x04;
const K_FILES_INFO: u8 = 0x05;
const K_PACK_INFO: u8 = 0x06;
const K_UNPACK_INFO: u8 = 0x07;
const K_SUB_STREAMS_INFO: u8 = 0x08;
const K_SIZE: u8 = 0x09;
const K_CRC: u8 = 0x0A;
const K_FOLDER: u8 = 0x0B;
const K_CODERS_UNPACK_SIZE: u8 = 0x0C;
const K_NUM_UNPACK_STREAM: u8 = 0x0D;
const K_NAME: u8 = 0x11;
const K_ENCODED_HEADER: u8 = 0x17;
/// The most coders, and streams into them, a folder may have (the reader's own limits).
const CODERS: u64 = 64;

/// Refused when the header of the 7z `file` says more than `max` files, folders or unpacked streams (or more than four
/// times `max` packed streams: a folder of BCJ2 has four). A header the reader will refuse anyway (larger than its
/// `memory_kb`, outside the file, an unfinished archive's) is left to it, or refused here as broken.
pub(super) fn check<R: Read + Seek>(file: &mut R, max: u64, memory_kb: usize) -> Result<(), Refused> {
    let length = file.seek(SeekFrom::End(0))?;
    file.seek(SeekFrom::Start(0))?;
    let mut start = [0u8; START as usize];
    file.read_exact(&mut start)?;
    if &start[..6] != SIGNATURE {
        return Err(broken("no 7z signature"));
    }
    let word = |at: usize| u64::from_le_bytes(start[at..at + 8].try_into().unwrap_or_default());
    let (offset, size) = (word(12), word(20));
    if offset == 0 && size == 0 {
        return Err(broken("an unfinished archive (no start header)"));
    }
    let at =
        START.checked_add(offset).filter(|&at| at <= length).ok_or_else(|| broken("its header is past its end"))?;
    if size > length - at || size > (memory_kb as u64).saturating_mul(1024) {
        // (the reader refuses it before it makes room for anything)
        return Ok(());
    }
    file.seek(SeekFrom::Start(at))?;
    let mut header = vec![0u8; usize::try_from(size).map_err(|_| broken("its header is too large"))?];
    file.read_exact(&mut header)?;
    let mut walk = Walk { input: header.as_slice(), max };
    match walk.byte()? {
        K_HEADER => walk.header(),
        K_ENCODED_HEADER => {
            let sub = walk.streams()?;
            let used = header.len() - walk.input.len();
            unpacked(file, &start, at, &header[1..used], sub, max, memory_kb)
        }
        _ => Err(broken("no header")),
    }
}

/// The packed header described by `streams` (an encoded header's streams, `sub`: with their substreams info),
/// unpacked by the reader and walked.
fn unpacked<R: Read + Seek>(
    file: &mut R,
    start: &[u8; START as usize],
    at: u64,
    streams: &[u8],
    sub: bool,
    max: u64,
    memory_kb: usize,
) -> Result<(), Refused> {
    // (a plain header whose one file, "h", is the packed header's stream; the reader wants substreams info for a file
    // with a stream, which an encoded header has not: an empty one, before the streams' `kEnd`)
    let mut plain = vec![K_HEADER, K_MAIN_STREAMS_INFO];
    if sub {
        plain.extend_from_slice(streams);
    } else {
        plain.extend_from_slice(&streams[..streams.len() - 1]);
        plain.extend_from_slice(&[K_SUB_STREAMS_INFO, K_END, K_END]);
    }
    plain.extend_from_slice(&[K_FILES_INFO, 1, K_NAME, 5, 0, b'h', 0, 0, 0, K_END, K_END]);
    let mut head = *start;
    head[12..20].copy_from_slice(&(at - START).to_le_bytes());
    head[20..28].copy_from_slice(&(plain.len() as u64).to_le_bytes());
    head[28..32].copy_from_slice(&content::crc::crc32(&plain).to_le_bytes());
    let crc = content::crc::crc32(&head[12..32]);
    head[8..12].copy_from_slice(&crc.to_le_bytes());
    let spliced = Spliced { file, head, at, header: plain, pos: 0 };
    let mut reader =
        ArchiveReader::new_with_memory_limit(spliced, Password::empty(), memory_kb).map_err(Refused::Reader)?;
    reader.set_thread_count(1);
    let mut walked = None;
    reader
        .for_each_entries_with_decision(|_, input| {
            let mut walk = Walk { input: io::BufReader::new(input), max };
            walked = Some(walk.byte().map_err(Refused::from).and_then(|nid| {
                if nid == K_HEADER { walk.header() } else { Err(broken("a packed header that is no header")) }
            }));
            Ok(sevenz_rust2::EntryDecision::Stop)
        })
        .map_err(Refused::Reader)?;
    walked.unwrap_or_else(|| Err(broken("a packed header with nothing in it")))
}

/// The archive's bytes with `head` for its start header and `header` at `at` in place of its own header.
struct Spliced<'a, R> {
    file: &'a mut R,
    head: [u8; START as usize],
    at: u64,
    header: Vec<u8>,
    pos: u64,
}

impl<R: Read + Seek> Read for Spliced<'_, R> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let n = if self.pos < START {
            let from = &self.head[usize::try_from(self.pos).unwrap_or(0)..];
            let n = from.len().min(buf.len());
            buf[..n].copy_from_slice(&from[..n]);
            n
        } else if self.pos < self.at {
            let want = usize::try_from(self.at - self.pos).unwrap_or(usize::MAX).min(buf.len());
            self.file.seek(SeekFrom::Start(self.pos))?;
            self.file.read(&mut buf[..want])?
        } else {
            let from = self.header.get(usize::try_from(self.pos - self.at).unwrap_or(usize::MAX)..).unwrap_or(&[]);
            let n = from.len().min(buf.len());
            buf[..n].copy_from_slice(&from[..n]);
            n
        };
        self.pos += n as u64;
        Ok(n)
    }
}

impl<R: Read + Seek> Seek for Spliced<'_, R> {
    fn seek(&mut self, to: SeekFrom) -> io::Result<u64> {
        let end = self.at + self.header.len() as u64;
        let pos = match to {
            SeekFrom::Start(n) => Some(n),
            SeekFrom::End(d) => end.checked_add_signed(d),
            SeekFrom::Current(d) => self.pos.checked_add_signed(d),
        };
        self.pos = pos.ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "a seek before the start"))?;
        Ok(self.pos)
    }
}

/// A header read in order, nothing of it kept.
struct Walk<R> {
    input: R,
    max: u64,
}

impl<R: Read> Walk<R> {
    fn byte(&mut self) -> io::Result<u8> {
        let mut b = [0u8];
        self.input.read_exact(&mut b)?;
        Ok(b[0])
    }

    /// A 7z number: its first byte's high bits say how many bytes follow.
    fn number(&mut self) -> io::Result<u64> {
        let first = self.byte()?;
        let mut value = 0u64;
        for i in 0..8 {
            let mask = 0x80u8 >> i;
            if first & mask == 0 {
                return Ok(value | (u64::from(first & mask.wrapping_sub(1)) << (8 * i)));
            }
            value |= u64::from(self.byte()?) << (8 * i);
        }
        Ok(value)
    }

    /// A number that counts things, refused past `max`.
    fn count(&mut self, max: u64) -> Result<u64, Refused> {
        let n = self.number()?;
        if n > max { Err(Refused::TooMany) } else { Ok(n) }
    }

    fn skip(&mut self, n: u64) -> io::Result<()> {
        if io::copy(&mut (&mut self.input).take(n), &mut io::sink())? == n {
            Ok(())
        } else {
            Err(io::ErrorKind::UnexpectedEof.into())
        }
    }

    /// `n` bits, one byte for each eight: how many are set.
    fn bits(&mut self, n: u64) -> io::Result<u64> {
        let mut set = 0;
        let mut left = n;
        while left > 0 {
            let byte = self.byte()?;
            let take = left.min(8);
            set += u64::from((byte >> (8 - take)).count_ones());
            left -= take;
        }
        Ok(set)
    }

    /// `n` CRCs, each there or not.
    fn digests(&mut self, n: u64) -> io::Result<()> {
        let there = if self.byte()? != 0 { n } else { self.bits(n)? };
        self.skip(there * 4)
    }

    /// From after `kHeader` to the file count, which is the last thing read.
    fn header(&mut self) -> Result<(), Refused> {
        let mut nid = self.byte()?;
        if nid == K_ARCHIVE_PROPERTIES {
            while self.byte()? != K_END {
                let n = self.number()?;
                self.skip(n)?;
            }
            nid = self.byte()?;
        }
        if nid == K_MAIN_STREAMS_INFO {
            self.streams()?;
            nid = self.byte()?;
        }
        if nid == K_FILES_INFO {
            self.count(self.max)?;
        }
        // (anything else, additional streams among it, the reader refuses itself)
        Ok(())
    }

    /// Streams info, to its `kEnd`: whether it has substreams info.
    fn streams(&mut self) -> Result<bool, Refused> {
        let mut nid = self.byte()?;
        if nid == K_PACK_INFO {
            self.number()?;
            let packed = self.count(self.max.saturating_mul(4))?;
            nid = self.byte()?;
            if nid == K_SIZE {
                for _ in 0..packed {
                    self.number()?;
                }
                nid = self.byte()?;
            }
            if nid == K_CRC {
                self.digests(packed)?;
                nid = self.byte()?;
            }
            if nid != K_END {
                return Err(broken("its pack info does not end"));
            }
            nid = self.byte()?;
        }
        // (each folder: whether it has its CRC, and how many streams it unpacks to)
        let mut folders: Vec<(bool, u64)> = Vec::new();
        if nid == K_UNPACK_INFO {
            if self.byte()? != K_FOLDER {
                return Err(broken("no folders in its unpack info"));
            }
            let n = self.count(self.max)?;
            if self.byte()? != 0 {
                return Err(broken("its folders are elsewhere"));
            }
            let mut outputs = 0u64;
            for _ in 0..n {
                outputs += self.folder()?;
            }
            folders = vec![(false, 1); usize::try_from(n).map_err(|_| Refused::TooMany)?];
            if self.byte()? != K_CODERS_UNPACK_SIZE {
                return Err(broken("no unpack sizes"));
            }
            for _ in 0..outputs {
                self.number()?;
            }
            nid = self.byte()?;
            if nid == K_CRC {
                if self.byte()? != 0 {
                    folders.iter_mut().for_each(|f| f.0 = true);
                } else {
                    let mut byte = 0;
                    for (i, f) in folders.iter_mut().enumerate() {
                        if i % 8 == 0 {
                            byte = self.byte()?;
                        }
                        f.0 = byte & (0x80 >> (i % 8)) != 0;
                    }
                }
                let there = folders.iter().filter(|f| f.0).count() as u64;
                self.skip(there * 4)?;
                nid = self.byte()?;
            }
            if nid != K_END {
                return Err(broken("its unpack info does not end"));
            }
            nid = self.byte()?;
        }
        let sub = nid == K_SUB_STREAMS_INFO;
        if sub {
            nid = self.byte()?;
            if nid == K_NUM_UNPACK_STREAM {
                let mut total = 0u64;
                for f in &mut folders {
                    f.1 = self.count(self.max)?;
                    total += f.1;
                    if total > self.max {
                        return Err(Refused::TooMany);
                    }
                }
                nid = self.byte()?;
            }
            if nid == K_SIZE {
                for f in &folders {
                    for _ in 1..f.1 {
                        self.number()?;
                    }
                }
                nid = self.byte()?;
            }
            if nid == K_CRC {
                let n = folders.iter().filter(|f| !(f.1 == 1 && f.0)).map(|f| f.1).sum();
                self.digests(n)?;
                nid = self.byte()?;
            }
            if nid != K_END {
                return Err(broken("its substreams info does not end"));
            }
            nid = self.byte()?;
        }
        if nid != K_END {
            return Err(broken("its streams info does not end"));
        }
        Ok(sub)
    }

    /// One folder: how many streams its coders unpack to.
    fn folder(&mut self) -> Result<u64, Refused> {
        let coders = self.number()?;
        if coders == 0 || coders > CODERS {
            return Err(broken("a folder of no coder or too many"));
        }
        let (mut inputs, mut outputs) = (0u64, 0u64);
        for _ in 0..coders {
            let flags = self.byte()?;
            if flags & 0x80 != 0 {
                return Err(broken("a coder with other methods"));
            }
            self.skip(u64::from(flags & 0x0F))?;
            if flags & 0x10 != 0 {
                inputs = inputs.saturating_add(self.number()?);
                outputs = outputs.saturating_add(self.number()?);
            } else {
                inputs += 1;
                outputs += 1;
            }
            if inputs > CODERS || outputs > CODERS {
                return Err(broken("a folder of too many streams"));
            }
            if flags & 0x20 != 0 {
                let n = self.number()?;
                self.skip(n)?;
            }
        }
        // (its bind pairs, one fewer than its outputs; then its packed streams, when more than one)
        for _ in 1..outputs {
            self.number()?;
            self.number()?;
        }
        let packed = (inputs + 1).checked_sub(outputs).ok_or_else(|| broken("a folder bound past its streams"))?;
        if packed > 1 {
            for _ in 0..packed {
                self.number()?;
            }
        }
        Ok(outputs)
    }
}
