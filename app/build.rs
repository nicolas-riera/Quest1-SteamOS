//! Finds the languages (lang/*.json: drop a file in, it is in the app), gives their strings to the pages, compiles the pages.
use std::{collections::BTreeMap, env, fs, path::PathBuf};

fn main() {
    println!("cargo:rerun-if-changed=lang");
    println!("cargo:rerun-if-changed=ui");
    println!("cargo:rerun-if-env-changed=Q1_VERSION");
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let root = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());

    let mut langs: Vec<_> = fs::read_dir("lang").unwrap().map(|e| e.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "json")).collect();
    langs.sort();
    let mut list = String::from("pub static LANGS: &[(&str, &str)] = &[\n");
    for p in &langs {
        let code = p.file_stem().unwrap().to_str().unwrap();
        let text = fs::read_to_string(p).unwrap();
        serde_json::from_str::<BTreeMap<String, String>>(&text).unwrap_or_else(|e| panic!("{}: {e}", p.display()));
        list += &format!("    ({code:?}, include_str!({:?})),\n", root.join(p).to_str().unwrap());
    }
    list += "];\n";
    let en: BTreeMap<String, String> = serde_json::from_str(&fs::read_to_string("lang/en.json").expect("lang/en.json")).unwrap();

    // the strings the pages use become the properties of a global T, so that a wrong name does not compile
    let mut used = Vec::new();
    for e in fs::read_dir("ui").unwrap() {
        let p = e.unwrap().path();
        if p.extension().is_some_and(|e| e == "slint") {
            let text = fs::read_to_string(&p).unwrap();
            for (i, _) in text.match_indices("T.") {
                if text[..i].ends_with(|c: char| c.is_alphanumeric() || c == '-' || c == '_') {
                    continue;
                }
                let key: String = text[i + 2..].chars().take_while(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == '-').collect();
                assert!(en.contains_key(&key), "{}: T.{key} is not in lang/en.json", p.display());
                used.push(key);
            }
        }
    }
    used.sort();
    used.dedup();
    let mut global = String::from("export global T {\n");
    #[cfg(feature = "window")]
    {
        list += "pub fn fill(t: &crate::ui::T, s: impl Fn(&str) -> String) {\n";
        for k in &used {
            list += &format!("    t.set_{}(s({k:?}).into());\n", k.replace('-', "_"));
        }
        list += "}\n";
    }
    for k in &used {
        global += &format!("    in property <string> {k}: {:?};\n", en[k]);
    }
    global += "}\n";
    let strings = out.join("strings.slint");
    write_if_new(&strings, &global);
    write_if_new(&out.join("lang.rs"), &list);

    // Google's adb and fastboot for this system, when build.sh fetched them
    println!("cargo:rerun-if-changed=platform-tools");
    let os = env::var("CARGO_CFG_TARGET_OS").unwrap();
    // (compressed: a third of their size) name, size, data
    let mut tools = String::from("static FILES: &[(&str, usize, &[u8])] = &[\n");
    let mut found: Vec<_> = fs::read_dir(root.join("platform-tools").join(&os)).into_iter().flatten().map(|e| e.unwrap().path()).collect();
    found.sort();
    for p in &found {
        let name = p.file_name().unwrap().to_str().unwrap();
        let data = fs::read(p).unwrap();
        let small = out.join(format!("{name}.zst"));
        fs::write(&small, zstd::bulk::compress(&data, 19).unwrap()).unwrap();
        tools += &format!("    ({name:?}, {}, include_bytes!({:?})),\n", data.len(), small.to_str().unwrap());
    }
    if found.is_empty() {
        println!("cargo:warning=no platform-tools/{os}: the program will use the adb and fastboot of the PATH (app/build.sh fetches them)");
    }
    write_if_new(&out.join("tools.rs"), &(tools + "];\n"));

    println!("cargo:rerun-if-changed=licences.txt");
    let licences = fs::read_to_string("licences.txt").unwrap_or_else(|_| "A development build: app/licences.py writes the licences.\n".into());
    fs::write(out.join("licences.zst"), zstd::bulk::compress(licences.as_bytes(), 19).unwrap()).unwrap();
    if os == "windows" {
        // the file's own icon and name, in the Explorer and the task bar
        let version = env::var("Q1_VERSION").unwrap_or("0.0.0".into());
        winresource::WindowsResource::new()
            .set_icon("assets/icon.ico")
            .set("ProductName", "Quest1-SteamOS")
            .set("FileDescription", "Quest1-SteamOS")
            .set("ProductVersion", &version)
            .set("FileVersion", &version)
            .compile()
            .unwrap();
    }

    #[cfg(feature = "window")]
    {
        let config = slint_build::CompilerConfiguration::new().with_library_paths([("strings".to_string(), strings)].into()).with_style("fluent".into());
        slint_build::compile_with_config("ui/main.slint", config).unwrap();
    }
}

fn write_if_new(p: &std::path::Path, s: &str) {
    if fs::read_to_string(p).ok().as_deref() != Some(s) {
        fs::write(p, s).unwrap();
    }
}
