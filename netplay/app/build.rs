//! On Windows, the program's icon and version information are resources compiled into it; Defender
//! takes an unsigned program without them for malware more readily.
fn main() {
    println!("cargo:rerun-if-changed=../packaging/sm64-online.ico");
    #[cfg(windows)]
    winresource::WindowsResource::new()
        .set_icon("../packaging/sm64-online.ico")
        .set("ProductName", "SM64 Splitscreen Online")
        .set("FileDescription", "SM64 Splitscreen Online")
        .set("CompanyName", "Flo Wolfe")
        .set("LegalCopyright", "© 2026 Flo Wolfe")
        .set("OriginalFilename", "sm64-online.exe")
        .set("InternalName", "sm64-online")
        .compile()
        .expect("embedding the Windows icon and version information");
}
