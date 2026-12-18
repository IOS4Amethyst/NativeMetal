// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Compile `cpp/pm4-a740` into a static archive so `nm-harness` can emit live Adreno 740
//! Sysmem / GMEM / Multi-Draw PM4 IBs directly against real `sheng` silicon over NMRP.

use std::env;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
    let repo_root = manifest_dir.join("../..");
    let pm4_dir = repo_root.join("cpp/pm4-a740");
    let schema_inc = repo_root.join("schema/include");
    let pm4_inc = pm4_dir.join("include");
    let mesa_inc = pm4_dir.join("third_party/mesa-registers/generated");
    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR"));

    println!("cargo:rerun-if-changed={}", pm4_dir.join("src").display());
    println!("cargo:rerun-if-changed={}", pm4_dir.join("include").display());
    println!("cargo:rerun-if-changed={}", schema_inc.display());

    // Gen7 (A740/A750) + Gen8 (A810) builds of every emitter source plus the chip dispatcher.
    let source_list = pm4_dir.join("sources.txt");
    println!("cargo:rerun-if-changed={}", source_list.display());
    let sources: Vec<String> = std::fs::read_to_string(&source_list)
        .expect("read cpp/pm4-a740/sources.txt")
        .lines()
        .map(str::trim)
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
        .map(str::to_owned)
        .collect();

    let cxx = env::var("CXX").unwrap_or_else(|_| "c++".to_string());
    let ar = env::var("AR").unwrap_or_else(|_| "ar".to_string());

    let mut objects: Vec<PathBuf> = Vec::with_capacity(sources.len());
    for src in &sources {
        let src_path = pm4_dir.join(src);
        let stem = src_path.file_stem().and_then(|s| s.to_str()).expect("source file name");
        let obj_path = out_dir.join(format!("{stem}.o"));
        let status = Command::new(&cxx)
            .args([
                "-std=c++20",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Wno-missing-field-initializers",
                "-c",
            ])
            .arg(format!("-I{}", schema_inc.display()))
            .arg(format!("-I{}", pm4_inc.display()))
            .arg(format!("-I{}", mesa_inc.display()))
            .arg(&src_path)
            .arg("-o")
            .arg(&obj_path)
            .status()
            .unwrap_or_else(|e| panic!("failed to invoke C++ compiler `{cxx}`: {e}"));
        assert!(
            status.success(),
            "compiling {} failed with status {status}",
            src_path.display()
        );
        objects.push(obj_path);
    }

    let lib_path = out_dir.join("libpm4_a740_harness.a");
    let mut ar_cmd = Command::new(&ar);
    ar_cmd.arg("rcs").arg(&lib_path);
    for obj in &objects {
        ar_cmd.arg(obj);
    }
    let ar_status = ar_cmd
        .status()
        .unwrap_or_else(|e| panic!("failed to invoke archiver `{ar}`: {e}"));
    assert!(ar_status.success(), "archiving libpm4_a740_harness.a failed");

    println!("cargo:rustc-link-search=native={}", out_dir.display());
    println!("cargo:rustc-link-lib=static=pm4_a740_harness");
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_else(|_| "linux".to_string());
    if target_os == "macos" {
        println!("cargo:rustc-link-lib=c++");
    } else {
        println!("cargo:rustc-link-lib=stdc++");
    }
}
