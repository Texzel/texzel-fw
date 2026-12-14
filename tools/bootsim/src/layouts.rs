//! The flash layouts of the boards, as the builds say them (the partition maps in `~/.cache/mf-build/<image>/pm.config` for CV1 and the Clip, the
//! devicetree of the ESP32-S3 build, the native_sim board). Sizes are bytes. docs/update-tests.md says where each number comes from.

use mcuboot_sys::{AreaDesc, FlashId};
use simflash::{Flash, SimFlash, SimMultiFlash};

pub struct Dev {
    pub id: u8,
    pub sectors: usize,
    pub sector: usize,
    /// Write block size of the flash driver (the simulator's "alignment").
    pub align: usize,
}

pub struct Area {
    pub name: &'static str,
    pub id: FlashId,
    pub base: usize,
    pub len: usize,
    pub dev: u8,
}

pub struct Layout {
    pub name: &'static str,
    pub images: usize,
    /// True when the board's MCUboot only overwrites (no swap, no test boot, no revert).
    pub overwrite: bool,
    pub devs: Vec<Dev>,
    pub areas: Vec<Area>,
}

fn area(name: &'static str, id: FlashId, base: usize, len: usize, dev: u8) -> Area {
    Area { name, id, base, len, dev }
}

pub fn by_name(name: &str) -> Option<Layout> {
    Some(match name {
        // native_sim: one 2 MB simulated flash, MCUboot's default swap with a scratch area (the board's devicetree).
        "nativesim" => Layout {
            name: "nativesim",
            images: 1,
            overwrite: false,
            devs: vec![Dev { id: 0, sectors: 512, sector: 4096, align: 1 }],
            areas: vec![
                area("primary0", FlashId::Image0, 0xc000, 0x69000, 0),
                area("secondary0", FlashId::Image1, 0x75000, 0x69000, 0),
                area("scratch", FlashId::ImageScratch, 0xde000, 0x1e000, 0),
            ],
        },
        // The same flash read by MCUboot's swap using offset (no scratch area). No Texzel board builds it: this layout exists so that tests compile and run
        // the swap_offset.c code (retired with the own bootloader, docs/archive.md) that no board does.
        "nativeoffset" => Layout {
            name: "nativeoffset",
            images: 1,
            overwrite: false,
            devs: vec![Dev { id: 0, sectors: 512, sector: 4096, align: 1 }],
            areas: vec![
                area("primary0", FlashId::Image0, 0xc000, 0x69000, 0),
                area("secondary0", FlashId::Image1, 0x75000, 0x69000, 0),
            ],
        },
        // ESP32-S3 (xiao_esp32s3, esp32s3_devkitc and devkitm: the devicetree partitions_0x0_amp_4M): 4 MB flash with a scratch partition.
        "esp32s3" => Layout {
            name: "esp32s3",
            images: 1,
            overwrite: false,
            devs: vec![Dev { id: 0, sectors: 1024, sector: 4096, align: 4 }],
            areas: vec![
                area("primary0", FlashId::Image0, 0x20000, 0x150000, 0),
                area("secondary0", FlashId::Image1, 0x170000, 0x150000, 0),
                area("scratch", FlashId::ImageScratch, 0x3e0000, 0x1f000, 0),
            ],
        },
        // Omi CV1 (boards/omi_cv1/sysbuild/pm_static_stock.yml): the application in the nRF5340's 1 MB, its second slot in the external flash,
        // and the network core's image (primary in the RAM flash the bootloader copies into the network core, second slot in the external flash).
        "cv1" => Layout {
            name: "cv1",
            images: 2,
            overwrite: false,
            devs: vec![
                Dev { id: 0, sectors: 256, sector: 4096, align: 4 },
                Dev { id: 1, sectors: 512, sector: 4096, align: 1 },
                Dev { id: 2, sectors: 64, sector: 4096, align: 4 },
            ],
            areas: vec![
                area("primary0", FlashId::Image0, 0x10000, 0xf0000, 0),
                area("secondary0", FlashId::Image1, 0x0, 0xf0000, 1),
                area("primary1", FlashId::Image2, 0x0, 0x40000, 2),
                area("secondary1", FlashId::Image3, 0xf0000, 0x40000, 1),
            ],
        },
        // reSpeaker Clip (Seeed's partition map with equal application slots, the retired own bootloader map, docs/archive.md): MCUboot takes the first
        // 0x16000, the second slots are in the 8 MB flash. Swap using move: no scratch area. Both application slots 0xe0000 (Seeed's were 0xea000 and 0xf0000).
        "clip" => Layout {
            name: "clip",
            images: 2,
            overwrite: false,
            devs: vec![
                Dev { id: 0, sectors: 256, sector: 4096, align: 4 },
                Dev { id: 1, sectors: 2048, sector: 4096, align: 1 },
                Dev { id: 2, sectors: 64, sector: 4096, align: 4 },
            ],
            areas: vec![
                area("primary0", FlashId::Image0, 0x16000, 0xe0000, 0),
                area("secondary0", FlashId::Image1, 0x0, 0xe0000, 1),
                area("primary1", FlashId::Image2, 0x0, 0x40000, 2),
                area("secondary1", FlashId::Image3, 0xf0000, 0x40000, 1),
            ],
        },
        // The Clip's map as Seeed ships it: the application's second slot (0xf0000) is larger than its primary (0xea000). Kept to show that MCUboot refuses it.
        // The CV1 map with the bootloader built with downgrade prevention (what the CV1 used to ask for). Kept to show what it does to an interrupted revert.
        "cv1dp" => {
            let mut l = by_name("cv1")?;
            l.name = "cv1dp";
            l
        }
        // The stock bootloaders (docs/stock-bootloaders.md): overwrite only, the map the board ships with. The CV1: Omi's map (the same areas as "cv1"); the Clip: Seeed's map (the same areas as "clipseeed").
        "cv1stock" => {
            let mut l = by_name("cv1")?;
            l.name = "cv1stock";
            l.overwrite = true;
            l
        }
        // The Clip's external flash is described with 64 KB sectors (Seeed's pm_static map: "external flash page=64KB"). With them MCUboot's overwrite only accepts Seeed's unequal slots
        // (the sector walk of boot_slots_compatible ends on both slots; no size is compared in overwrite only). The sector size is NOT confirmed from a source: "clipstock4k" is the same board
        // with 4 KB sectors, where the application image is refused ("slots are not compatible"), kept to show what a check on a board decides.
        "clipstock" => {
            let mut l = by_name("clipseeed")?;
            l.name = "clipstock";
            l.overwrite = true;
            l.devs[1] = Dev { id: 1, sectors: 128, sector: 65536, align: 1 };
            l
        }
        "clipstock4k" => {
            let mut l = by_name("clipseeed")?;
            l.name = "clipstock4k";
            l.overwrite = true;
            l
        }
        "clipseeed" => {
            let mut l = by_name("clip")?;
            l.name = "clipseeed";
            l.areas = vec![
                area("primary0", FlashId::Image0, 0x16000, 0xea000, 0),
                area("secondary0", FlashId::Image1, 0x0, 0xf0000, 1),
                area("primary1", FlashId::Image2, 0x0, 0x40000, 2),
                area("secondary1", FlashId::Image3, 0xf0000, 0x40000, 1),
            ];
            l
        }
        _ => return None,
    })
}

pub fn names() -> &'static [&'static str] {
    &["nativesim", "nativeoffset", "esp32s3", "cv1", "cv1dp", "clip", "clipseeed", "cv1stock", "clipstock", "clipstock4k"]
}

impl Layout {
    pub fn area(&self, name: &str) -> Option<&Area> {
        self.areas.iter().find(|a| a.name == name)
    }

    /// Erased flash devices and the area table MCUboot reads.
    pub fn build(&self) -> (SimMultiFlash, AreaDesc) {
        let mut flash = SimMultiFlash::new();
        let mut desc = AreaDesc::new();
        for d in &self.devs {
            let dev = SimFlash::new(vec![d.sector; d.sectors], d.align, 0xff);
            desc.add_flash_sectors(d.id, &dev);
            flash.insert(d.id, dev);
        }
        // the simulator wants the areas added in the order of their ids (primary 0, secondary 0, scratch, primary 1, secondary 1)
        let mut ordered: Vec<&Area> = self.areas.iter().collect();
        ordered.sort_by_key(|a| a.id as u8);
        for a in ordered {
            desc.add_image(a.base, a.len, a.id, a.dev);
        }
        (flash, desc)
    }

}

/// The write block size of the device an area lives on.
pub fn align_of(flash: &SimMultiFlash, dev: u8) -> usize {
    flash.get(&dev).expect("device").align()
}
