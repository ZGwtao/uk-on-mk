use std::{env, path::PathBuf, process::Command};

fn main() {
    println!("cargo:rerun-if-changed=src/common.c");
    println!("cargo:rerun-if-changed=src/net.c");
    println!("cargo:rerun-if-changed=src/tx.c");
    println!("cargo:rerun-if-changed=src/rx.c");
    println!("cargo:rerun-if-changed=src/buffer.h");
    println!("cargo:rerun-if-changed=src/timer.c");
    println!("cargo:rerun-if-env-changed=SDDF");
    if env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("none") {
        return;
    }

    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let sddf = PathBuf::from(env::var("SDDF").expect("SDDF is required"));
    println!("cargo:rerun-if-changed={}", sddf.join("include").display());
    let sdk = env::var("MICROKIT_SDK").expect("MICROKIT_SDK is required");
    let board = env::var("MICROKIT_BOARD").unwrap_or_else(|_| "qemu_virt_aarch64".into());
    let target = match env::var("CARGO_CFG_TARGET_ARCH").as_deref() {
        Ok("x86_64") => "x86_64-none-elf",
        Ok("aarch64") => "aarch64-none-elf",
        other => panic!("unsupported target arch: {other:?}"),
    };
    let config = env::var("MICROKIT_CONFIG").unwrap_or_else(|_| "debug".into());
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let mut objects = Vec::new();
    for source in ["common", "net", "tx", "rx", "timer"] {
        let object = out.join(format!("sddf_{source}.o"));
        assert!(Command::new("clang")
            .args([format!("--target={target}"), "-std=gnu11".into(), "-O2".into(), "-ffreestanding".into(), "-c".into()])
            .arg(manifest.join(format!("src/{source}.c")))
            .arg(format!("-I{sdk}/board/{board}/{config}/include"))
            .arg(format!("-I{}/include", sddf.display()))
            .arg(format!("-I{}/include/microkit", sddf.display()))
            .arg(format!("-I{}/include/sddf/util/custom_libc", sddf.display()))
            .arg("-o")
            .arg(&object)
            .status().unwrap().success());
        objects.push(object);
    }
    if target == "x86_64-none-elf" {
        let object = out.join("sddf_arch_timestamp_counter.o");
        assert!(Command::new("clang")
            .args([format!("--target={target}"), "-std=gnu11".into(), "-O2".into(), "-ffreestanding".into(), "-c".into()])
            .arg(sddf.join("util/arch_timestamp_counter.c"))
            .arg(format!("-I{sdk}/board/{board}/{config}/include"))
            .arg(format!("-I{}/include", sddf.display()))
            .arg(format!("-I{}/include/microkit", sddf.display()))
            .arg(format!("-I{}/include/sddf/util/custom_libc", sddf.display()))
            .arg("-o").arg(&object).status().unwrap().success());
        objects.push(object);
    }
    let archive = out.join("libsddf_rs.a");
    let _ = std::fs::remove_file(&archive);
    let mut ar = Command::new("llvm-ar");
    ar.arg("crs").arg(&archive).args(&objects);
    assert!(ar.status().unwrap().success());
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=sddf_rs");
}
