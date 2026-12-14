//! mfbootsim: MCUboot's own simulator (the real bootutil C code, in a flash simulator that can stop after any number of flash operations) on the
//! Texzel layouts, as a command line tool, so that images made by imgtool can be put in the slots and booted. See docs/update-tests.md.
//!
//!   mfbootsim profile
//!   mfbootsim <layout> [--state DIR] [--dev N=FILE ...] <command> ...
//!
//! Commands: init | put AREA FILE | mark AREA test|perm|confirm | boot [--stop N] | swaptype IMAGE | info [--hash-len AREA=N ...]
//!           | dump AREA FILE | sweep [--hash-len AREA=N ...] | sweep2 | swapsize AREA VALUE
//! Areas: primary0 secondary0 primary1 secondary1 scratch. The state is DIR/dev<N>.bin for every flash device of the layout (--dev N=FILE
//! overrides one, which is how the native_sim flash file is used in place). Every command prints one JSON line.

mod layouts;

use std::collections::BTreeMap;
use std::ffi::c_void;
use std::fs;
use std::path::PathBuf;
use std::process::exit;

use mcuboot_sys::api::{self, CSimContext};
use mcuboot_sys::{c, AreaDesc};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use simflash::{Flash, SimFlash, SimMultiFlash};

use layouts::Layout;

extern "C" {
    fn mf_set_pending(ctx: *mut CSimContext, adesc: *const c_void, image: i32, permanent: i32) -> i32;
    fn mf_set_confirmed(ctx: *mut CSimContext, adesc: *const c_void, image: i32) -> i32;
    fn mf_swap_type(ctx: *mut CSimContext, adesc: *const c_void, image: i32) -> i32;
    fn mf_slot_state(ctx: *mut CSimContext, adesc: *const c_void, image: i32, secondary: i32, out: *mut u8) -> i32;
    fn mf_set_torn(on: i32);
    fn mf_swap_size_off(ctx: *mut CSimContext, adesc: *const c_void, image: i32, secondary: i32) -> u32;
}

const IMAGE_MAGIC: u32 = 0x96f3b83d;

/// MFBOOTSIM_LOG=debug prints what MCUboot's own log says (its BOOT_LOG_* lines go through the simulator's log hook) on stderr.
struct StderrLog;

impl log::Log for StderrLog {
    fn enabled(&self, _: &log::Metadata) -> bool {
        true
    }
    fn log(&self, r: &log::Record) {
        eprintln!("[{}] {}", r.level(), r.args());
    }
    fn flush(&self) {}
}

static LOGGER: StderrLog = StderrLog;

fn init_log() {
    if let Ok(level) = std::env::var("MFBOOTSIM_LOG") {
        if let Ok(l) = level.parse::<log::LevelFilter>() {
            let _ = log::set_logger(&LOGGER);
            log::set_max_level(l);
        }
    }
}

fn die(msg: &str) -> ! {
    eprintln!("mfbootsim: {msg}");
    exit(2);
}

struct Opts {
    state: Option<PathBuf>,
    devs: BTreeMap<u8, PathBuf>,
    stop: Option<i32>,
    step: i32,
    first: i32,
    second: i32,
    torn: bool,
    counter: Option<u32>,
    hash_len: BTreeMap<String, usize>,
    rest: Vec<String>,
}

fn parse(args: Vec<String>) -> Opts {
    let mut o = Opts { state: None, devs: BTreeMap::new(), stop: None, step: 1, first: 40, second: 14, torn: false, counter: None, hash_len: BTreeMap::new(), rest: vec![] };
    let mut it = args.into_iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--state" => o.state = Some(PathBuf::from(it.next().unwrap_or_else(|| die("--state needs a folder")))),
            "--dev" => {
                let v = it.next().unwrap_or_else(|| die("--dev needs N=FILE"));
                let (n, f) = v.split_once('=').unwrap_or_else(|| die("--dev needs N=FILE"));
                o.devs.insert(n.parse().unwrap_or_else(|_| die("--dev N is a number")), PathBuf::from(f));
            }
            "--stop" => o.stop = Some(it.next().and_then(|v| v.parse().ok()).unwrap_or_else(|| die("--stop needs a number"))),
            "--step" => o.step = it.next().and_then(|v| v.parse().ok()).filter(|&s| s >= 1).unwrap_or_else(|| die("--step needs a number from 1")),
            "--torn" => o.torn = true,
            "--counter" => o.counter = Some(it.next().and_then(|v| v.parse().ok()).unwrap_or_else(|| die("--counter needs a number"))),
            "--first" => o.first = it.next().and_then(|v| v.parse().ok()).filter(|&s| s >= 1).unwrap_or_else(|| die("--first needs a number from 1")),
            "--second" => o.second = it.next().and_then(|v| v.parse().ok()).filter(|&s| s >= 1).unwrap_or_else(|| die("--second needs a number from 1")),
            "--hash-len" => {
                let v = it.next().unwrap_or_else(|| die("--hash-len needs AREA=N"));
                let (n, l) = v.split_once('=').unwrap_or_else(|| die("--hash-len needs AREA=N"));
                o.hash_len.insert(n.to_string(), l.parse().unwrap_or_else(|_| die("--hash-len N is a number")));
            }
            _ => o.rest.push(a),
        }
    }
    o
}

fn profile() -> Value {
    json!({
        "sig_rsa": cfg!(feature = "sig-rsa"),
        "overwrite_only": cfg!(feature = "overwrite-only"),
        "downgrade_prevention": cfg!(feature = "downgrade-prevention"),
        "validate_primary_slot": cfg!(feature = "validate-primary-slot"),
        "multiimage": cfg!(feature = "multiimage"),
        "swap_move": cfg!(feature = "swap-move"),
        "swap_offset": cfg!(feature = "swap-offset"),
        "swap_scratch": !cfg!(feature = "overwrite-only") && !cfg!(feature = "swap-move") && !cfg!(feature = "swap-offset"),
        "max_align": c::boot_max_align(),
        "trailer_size_align_4": c::boot_trailer_sz(4),
        "trailer_size_align_1": c::boot_trailer_sz(1),
    })
}

fn dev_path(o: &Opts, id: u8) -> PathBuf {
    if let Some(p) = o.devs.get(&id) {
        return p.clone();
    }
    match &o.state {
        Some(d) => d.join(format!("dev{id}.bin")),
        None => die("give --state DIR or --dev N=FILE"),
    }
}

/// Put the bytes of a flash file into a simulated device. Only blocks that differ from the erased value are written, so that the device
/// behaves as if it had been written in the field (a block written once cannot be written again before an erase).
fn load_dev(dev: &mut SimFlash, file: &PathBuf) {
    let data = fs::read(file).unwrap_or_else(|e| die(&format!("{}: {e}", file.display())));
    if data.len() != dev.device_size() {
        die(&format!("{} is {} bytes, the device is {}", file.display(), data.len(), dev.device_size()));
    }
    let (a, e) = (dev.align(), dev.erased_val());
    for off in (0..data.len()).step_by(a) {
        let blk = &data[off..off + a];
        if blk.iter().any(|&b| b != e) {
            dev.write(off, blk).unwrap_or_else(|x| die(&format!("loading {}: {x}", file.display())));
        }
    }
}

fn load(l: &Layout, o: &Opts) -> (SimMultiFlash, AreaDesc) {
    let (mut flash, desc) = l.build();
    for d in &l.devs {
        let p = dev_path(o, d.id);
        if p.exists() {
            load_dev(flash.get_mut(&d.id).unwrap(), &p);
        }
    }
    (flash, desc)
}

fn save(l: &Layout, o: &Opts, flash: &SimMultiFlash) {
    for d in &l.devs {
        let p = dev_path(o, d.id);
        flash[&d.id].write_file(&p).unwrap_or_else(|e| die(&format!("{}: {e}", p.display())));
    }
}

fn with_flash<R>(flash: &mut SimMultiFlash, f: impl FnOnce() -> R) -> R {
    for (&id, fl) in flash.iter_mut() {
        api::set_flash(id, fl);
    }
    let r = f();
    for &id in flash.keys() {
        api::clear_flash(id);
    }
    r
}

fn read_area(l: &Layout, flash: &SimMultiFlash, name: &str) -> Vec<u8> {
    let a = l.area(name).unwrap_or_else(|| die(&format!("the layout {} has no area {name}", l.name)));
    let mut buf = vec![0u8; a.len];
    flash[&a.dev].read(a.base, &mut buf).unwrap();
    buf
}

fn header_of(buf: &[u8]) -> Value {
    let u32_at = |o: usize| u32::from_le_bytes(buf[o..o + 4].try_into().unwrap());
    if buf.len() < 32 || u32_at(0) != IMAGE_MAGIC {
        return Value::Null;
    }
    let hdr = u16::from_le_bytes(buf[8..10].try_into().unwrap());
    let prot = u16::from_le_bytes(buf[10..12].try_into().unwrap());
    let size = u32_at(12);
    let rev = u16::from_le_bytes(buf[22..24].try_into().unwrap());
    json!({ "version": format!("{}.{}.{}+{}", buf[20], buf[21], rev, u32_at(24)), "hdr_size": hdr, "protected_tlv": prot, "img_size": size, "flags": u32_at(16) })
}

fn sha(buf: &[u8]) -> String {
    Sha256::digest(buf).iter().map(|b| format!("{b:02x}")).collect()
}

/// The state of every slot as MCUboot reads it: header, the sha256 of the first `hash_len` bytes, and the trailer.
fn summary(l: &Layout, flash: &mut SimMultiFlash, desc: &AreaDesc, hash_len: &BTreeMap<String, usize>) -> Value {
    let mut out = serde_json::Map::new();
    let adesc = desc.get_c();
    let mut ctx = CSimContext::default();
    for a in &l.areas {
        let buf = read_area(l, flash, a.name);
        let mut v = json!({ "header": header_of(&buf) });
        if let Some(&n) = hash_len.get(a.name) {
            v["sha256"] = json!(sha(&buf[..n.min(buf.len())]));
        }
        if a.name != "scratch" {
            let image = a.name.trim_start_matches(|c: char| c.is_alphabetic()).parse::<i32>().unwrap();
            let secondary = a.name.starts_with("secondary") as i32;
            let mut st = [0u8; 4];
            let rc = with_flash(flash, || unsafe { mf_slot_state(&mut ctx, &*adesc as *const _ as *const c_void, image, secondary, st.as_mut_ptr()) });
            v["trailer"] = json!({ "rc": rc, "magic": st[0], "swap_type": st[1], "copy_done": st[2], "image_ok": st[3] });
        }
        out.insert(a.name.to_string(), v);
    }
    Value::Object(out)
}

/// One run of MCUboot's boot_go. `stop` stops it after that many flash operations (a power cut); the number of operations a complete run needs is returned.
fn boot(flash: &mut SimMultiFlash, desc: &AreaDesc, stop: i32) -> (Value, i32) {
    let mut counter = stop;
    let r = c::boot_go(flash, desc, Some(&mut counter), None, false);
    let ops = if stop == 0 { -counter } else { stop - counter };
    let v = match &r {
        c::BootGoResult::Stopped => json!({ "outcome": "stopped" }),
        c::BootGoResult::Normal { result, asserts, resp } => {
            json!({ "outcome": if *result == 0 { "booted" } else { "refused" }, "rc": result, "asserts": asserts, "image_off": resp.image_off, "flash_dev_id": resp.flash_dev_id })
        }
    };
    (v, ops)
}

fn main() {
    init_log();
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() {
        die("usage: mfbootsim profile | <layout> [--state DIR] [--dev N=FILE] <command> ... (layouts: nativesim esp32s3 cv1 clip)");
    }
    if args[0] == "profile" {
        println!("{}", profile());
        return;
    }
    let lname = args.remove(0);
    let l = layouts::by_name(&lname).unwrap_or_else(|| die(&format!("no layout {lname} (have {})", layouts::names().join(" "))));
    if l.overwrite != cfg!(feature = "overwrite-only") || (l.images == 2) != cfg!(feature = "multiimage") {
        die(&format!("the layout {} needs the {} build of mfbootsim (tools/bootsim/build)", l.name, if l.overwrite { "overwrite only, two image" } else { "swap" }));
    }
    let o = parse(args);
    let cmd = o.rest.first().cloned().unwrap_or_else(|| die("no command"));
    let arg = |i: usize| o.rest.get(i).cloned().unwrap_or_else(|| die("missing argument"));

    match cmd.as_str() {
        "init" => {
            let (flash, _) = l.build();
            if let Some(d) = &o.state {
                fs::create_dir_all(d).unwrap();
            }
            save(&l, &o, &flash);
            println!("{}", json!({ "ok": true }));
        }
        "put" => {
            let a = l.area(&arg(1)).unwrap_or_else(|| die("no such area"));
            let data = fs::read(arg(2)).unwrap_or_else(|e| die(&format!("{e}")));
            let (mut flash, _) = load(&l, &o);
            let align = layouts::align_of(&flash, a.dev);
            let need = data.len() + if a.name == "scratch" { 0 } else { c::boot_trailer_sz(align as u32) as usize };
            if need > a.len {
                println!("{}", json!({ "ok": false, "error": "too_big", "need": need, "area": a.len }));
                exit(1);
            }
            let dev = flash.get_mut(&a.dev).unwrap();
            dev.erase(a.base, a.len).unwrap();
            let mut padded = data;
            while padded.len() % align != 0 {
                padded.push(0xff);
            }
            dev.write(a.base, &padded).unwrap();
            save(&l, &o, &flash);
            println!("{}", json!({ "ok": true, "area": a.name, "bytes": padded.len() }));
        }
        "mark" => {
            let name = arg(1);
            let how = arg(2);
            let image = name.trim_start_matches(|c: char| c.is_alphabetic()).parse::<i32>().unwrap_or_else(|_| die("area is primaryN or secondaryN"));
            let (mut flash, desc) = load(&l, &o);
            let adesc = desc.get_c();
            let mut ctx = CSimContext::default();
            let p = &*adesc as *const _ as *const c_void;
            let rc = with_flash(&mut flash, || unsafe {
                match how.as_str() {
                    "test" => mf_set_pending(&mut ctx, p, image, 0),
                    "perm" => mf_set_pending(&mut ctx, p, image, 1),
                    "confirm" => mf_set_confirmed(&mut ctx, p, image),
                    _ => die("mark test, perm or confirm"),
                }
            });
            save(&l, &o, &flash);
            println!("{}", json!({ "rc": rc }));
        }
        "swapsize" => {
            // Mcuboot PR 2997 and 3013: overwrite the swap size a slot's trailer holds (the value a swap in progress stored) with any number, as
            // a flash that was corrupted, or never written, would hold it. The sector is erased and written again, as a field repair tool would.
            let name = arg(1);
            let value = {
                let v = arg(2);
                match v.strip_prefix("0x") {
                    Some(h) => u32::from_str_radix(h, 16),
                    None => v.parse(),
                }
                .unwrap_or_else(|_| die("swapsize AREA VALUE (a number, or 0x...)"))
            };
            let a = l.area(&name).unwrap_or_else(|| die("no such area"));
            let image = if name == "scratch" { 0 } else { name.trim_start_matches(|c: char| c.is_alphabetic()).parse::<i32>().unwrap_or_else(|_| die("area is primaryN, secondaryN or scratch")) };
            let which = if name == "scratch" { 2 } else { name.starts_with("secondary") as i32 };
            let (mut flash, desc) = load(&l, &o);
            let adesc = desc.get_c();
            let mut ctx = CSimContext::default();
            let off = with_flash(&mut flash, || unsafe { mf_swap_size_off(&mut ctx, &*adesc as *const _ as *const c_void, image, which) }) as usize;
            if off == 0 {
                die("the slot could not be opened");
            }
            let dev = flash.get_mut(&a.dev).unwrap();
            let sector = l.devs.iter().find(|d| d.id == a.dev).unwrap().sector;
            let at = a.base + off;
            let start = at / sector * sector;
            let mut buf = vec![0u8; sector];
            dev.read(start, &mut buf).unwrap();
            let before = u32::from_le_bytes(buf[at - start..at - start + 4].try_into().unwrap());
            buf[at - start..at - start + 4].copy_from_slice(&value.to_le_bytes());
            dev.erase(start, sector).unwrap();
            let (al, e) = (dev.align(), dev.erased_val());
            for o2 in (0..sector).step_by(al) {
                let blk = &buf[o2..o2 + al];
                if blk.iter().any(|&b| b != e) {
                    dev.write(start + o2, blk).unwrap();
                }
            }
            save(&l, &o, &flash);
            println!("{}", json!({ "ok": true, "area": a.name, "offset": off, "before": before, "after": value }));
        }
        "swaptype" => {
            let image: i32 = arg(1).parse().unwrap_or_else(|_| die("swaptype IMAGE"));
            let (mut flash, desc) = load(&l, &o);
            let adesc = desc.get_c();
            let mut ctx = CSimContext::default();
            let t = with_flash(&mut flash, || unsafe { mf_swap_type(&mut ctx, &*adesc as *const _ as *const c_void, image) });
            let name = match t { 1 => "none", 2 => "test", 3 => "perm", 4 => "revert", 5 => "fail", _ => "other" };
            println!("{}", json!({ "swap_type": t, "name": name }));
        }
        "boot" => {
            let (mut flash, desc) = load(&l, &o);
            // the one time programmable counter of the board is the state of the process (it lives in memory, as the simulator keeps it), so a
            // run says what the board holds with --counter N and reads it back after the boot. It only means something in a build with hw-rollback-protection.
            if let Some(n) = o.counter {
                c::set_security_counter(0, n);
                c::set_security_counter(1, n);
            }
            let (mut v, ops) = boot(&mut flash, &desc, o.stop.unwrap_or(0));
            v["flash_ops"] = json!(ops);
            v["counter_after"] = json!(c::get_security_counter(0));
            save(&l, &o, &flash);
            println!("{v}");
        }
        "info" => {
            let (mut flash, desc) = load(&l, &o);
            println!("{}", summary(&l, &mut flash, &desc, &o.hash_len));
        }
        "dump" => {
            let (flash, _) = load(&l, &o);
            fs::write(arg(2), read_area(&l, &flash, &arg(1))).unwrap();
            println!("{}", json!({ "ok": true }));
        }
        "sweep" => {
            // A power cut after each flash operation of one boot, then a normal boot. Whatever the cut, the slots must end as the boot
            // would have left them (the caller checks what that is).
            let (base, desc) = load(&l, &o);
            let mut clean = base.clone();
            let (first, total) = boot(&mut clean, &desc, 0);
            let mut runs = vec![];
            for n in 1..=total {
                // --step K cuts the power at every Kth operation, and at every one of the first and last 40 (where the trailer is written)
                if o.step > 1 && n > 40 && n <= total - 40 && n % o.step != 0 {
                    continue;
                }
                let mut f = base.clone();
                let (cut, _) = boot(&mut f, &desc, n);
                let (after, _) = boot(&mut f, &desc, 0);
                runs.push(json!({ "stop": n, "cut": cut["outcome"], "after": after, "slots": summary(&l, &mut f, &desc, &o.hash_len) }));
            }
            println!("{}", json!({ "total_ops": total, "clean": first, "clean_slots": summary(&l, &mut clean, &desc, &o.hash_len), "runs": runs }));
        }
        "sweep2" => {
            // Two power cuts in a row (mcuboot issue 3009): the first after each of the first `--first` flash operations of one boot, the second
            // after each of the first `--second` operations of the boot that follows, then a normal boot. Pairs where the first cut did not stop the boot,
            // or the second did not, are left out: the cuts are what is under test.
            // With --torn the write that a cut stops is half done (a magic that reads as bad), as a real flash leaves it.
            let (base, desc) = load(&l, &o);
            let mut runs = vec![];
            for n1 in 1..=o.first {
                let mut f = base.clone();
                unsafe { mf_set_torn(o.torn as i32) };
                let (cut1, _) = boot(&mut f, &desc, n1);
                if cut1["outcome"] != "stopped" {
                    break;
                }
                for n2 in 1..=o.second {
                    let mut g = f.clone();
                    unsafe { mf_set_torn(o.torn as i32) };
                    let (cut2, _) = boot(&mut g, &desc, n2);
                    if cut2["outcome"] != "stopped" {
                        break;
                    }
                    unsafe { mf_set_torn(0) };
                    let (after, _) = boot(&mut g, &desc, 0);
                    runs.push(json!({ "first": n1, "second": n2, "after": after, "slots": summary(&l, &mut g, &desc, &o.hash_len) }));
                }
            }
            unsafe { mf_set_torn(0) };
            println!("{}", json!({ "runs": runs }));
        }
        _ => die("unknown command"),
    }
}
