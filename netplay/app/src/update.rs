//! Updates from GitHub releases, as in Frameback: find a newer release, download this platform's build,
//! check it against the release's SHA256SUMS, and install it with a small script that runs after the
//! app quits. The build replaces the app bundle on macOS and the program itself elsewhere (each
//! release has it alone in its archive: .github/workflows/build.yml).

use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
const REPO: &str = "florence-wolfe/sm64-splitscreen-online";
const CHECKSUMS: &str = "SHA256SUMS";

#[derive(Clone, Debug, PartialEq)]
pub struct Release {
    pub version: String,
    asset_name: String,
    asset_url: String,
    checksums_url: String,
}

/// This platform's release build (.github/workflows/build.yml).
fn asset_name() -> &'static str {
    if cfg!(target_os = "macos") {
        "sm64-online-macos-arm64.zip"
    } else if cfg!(target_os = "windows") {
        "sm64-online-windows-x64.zip"
    } else {
        "sm64-online-linux-x64.tar.gz"
    }
}

/// `1.2.3` or `v1.2.3`. Versions with a suffix (`1.2.3-rc.1`) are pre-releases and never offered.
fn parse_version(version: &str) -> Option<(u64, u64, u64)> {
    let mut parts = version.strip_prefix('v').unwrap_or(version).split('.');
    let mut next = || parts.next()?.parse().ok();
    let parsed = (next()?, next()?, next()?);
    parts.next().is_none().then_some(parsed)
}

fn is_newer(candidate: &str, current: &str) -> bool {
    matches!((parse_version(candidate), parse_version(current)), (Some(c), Some(v)) if c > v)
}

/// Reads GitHub's latest-release JSON; Some if it's newer than `current` and has a build for this
/// platform plus checksums. tools/release.sh makes the release with the ROM patch before GitHub Actions
/// adds the builds and checksums, so until then there's nothing to offer.
fn parse_release(json: &serde_json::Value, current: &str) -> Option<Release> {
    let tag = json["tag_name"].as_str()?;
    if !is_newer(tag, current) || json["prerelease"].as_bool() == Some(true) {
        return None;
    }
    let assets = json["assets"].as_array()?;
    let url = |name: &str| assets.iter().find(|a| a["name"].as_str() == Some(name))?["browser_download_url"].as_str().map(str::to_string);
    Some(Release {
        asset_url: url(asset_name())?,
        checksums_url: url(CHECKSUMS)?,
        asset_name: asset_name().to_string(),
        version: tag.trim_start_matches('v').to_string(),
    })
}

fn get(url: &str) -> Result<ureq::http::Response<ureq::Body>, String> {
    ureq::get(url)
        .header("User-Agent", concat!("sm64-online/", env!("CARGO_PKG_VERSION")))
        .header("Accept", "application/vnd.github+json")
        .call()
        .map_err(|e| format!("{url}: {e}"))
}

/// The newest release, if it's newer than this build.
pub fn check() -> Result<Option<Release>, String> {
    let url = format!("https://api.github.com/repos/{REPO}/releases/latest");
    let body = get(&url)?.body_mut().read_to_string().map_err(|e| format!("checking for updates: {e}"))?;
    let json: serde_json::Value = serde_json::from_str(&body).map_err(|e| format!("checking for updates: {e}"))?;
    Ok(parse_release(&json, VERSION))
}

/// The expected SHA-256 (hex) of `name` in a SHA256SUMS file.
fn expected_hash<'a>(checksums: &'a str, name: &str) -> Option<&'a str> {
    checksums.lines().find_map(|line| {
        let (hash, file) = line.split_once(char::is_whitespace)?;
        (file.trim().trim_start_matches('*') == name).then_some(hash)
    })
}

/// Downloads the release's build into `dir`, refusing it unless it matches SHA256SUMS.
pub fn download(release: &Release, dir: &Path) -> Result<PathBuf, String> {
    use sha2::{Digest, Sha256};
    let io = |e: std::io::Error| format!("downloading the update: {e}");
    let checksums = get(&release.checksums_url)?.body_mut().read_to_string().map_err(|e| format!("downloading {CHECKSUMS}: {e}"))?;
    let expected = expected_hash(&checksums, &release.asset_name).ok_or(format!("{} isn't in {CHECKSUMS}", release.asset_name))?.to_lowercase();

    std::fs::create_dir_all(dir).map_err(io)?;
    let path = dir.join(&release.asset_name);
    let mut file = std::fs::File::create(&path).map_err(io)?;
    let mut reader = get(&release.asset_url)?.into_body().into_reader();
    let mut hasher = Sha256::new();
    let mut buf = vec![0; 1 << 16];
    loop {
        let n = reader.read(&mut buf).map_err(io)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
        file.write_all(&buf[..n]).map_err(io)?;
    }
    let actual: String = hasher.finalize().iter().map(|b| format!("{b:02x}")).collect();
    if actual != expected {
        let _ = std::fs::remove_file(&path);
        return Err("the download doesn't match its checksum".into());
    }
    Ok(path)
}

/// What an update replaces: the app bundle on macOS, the program elsewhere. None for development builds
/// (run from cargo's target folder) and a Mac program outside its bundle, which never update.
pub fn install_path() -> Option<PathBuf> {
    let exe = std::env::current_exe().ok()?;
    if exe.components().any(|c| c.as_os_str() == "target") {
        return None;
    }
    if cfg!(target_os = "macos") {
        // SM64 Splitscreen Online.app/Contents/MacOS/sm64-online
        let app = exe.parent()?.parent()?.parent()?;
        (app.extension()? == "app").then(|| app.to_path_buf())
    } else {
        Some(exe)
    }
}

/// Why the last update failed, left by the install script for the next launch.
fn failure_notice() -> PathBuf {
    std::env::temp_dir().join("sm64-online-update-failed.txt")
}

pub fn take_failure_notice() -> Option<String> {
    let path = failure_notice();
    let text = std::fs::read_to_string(&path).ok()?;
    let _ = std::fs::remove_file(path);
    Some(text.trim().to_string()).filter(|t| !t.is_empty())
}

const MACOS_INSTALL: &str = r#"
fail() { echo "$1" > "$NOTICE"; [ "$RELAUNCH" = 1 ] && open "$APP"; exit 1; }
while kill -0 "$APP_PID" 2>/dev/null; do sleep 0.2; done
staging=$(mktemp -d) || fail "Couldn't make a folder to unpack the update."
ditto -x -k "$ARCHIVE" "$staging" || fail "Couldn't unpack the update."
new=$(find "$staging" -maxdepth 1 -name '*.app' | head -n 1)
[ -n "$new" ] || fail "The update has no app in it."
rm -rf "$APP.old"
mv "$APP" "$APP.old" || fail "Couldn't move $APP aside."
if mv "$new" "$APP"; then
    rm -rf "$APP.old" "$staging" "$ARCHIVE"
else
    mv "$APP.old" "$APP"
    fail "Couldn't put the update in place."
fi
[ "$RELAUNCH" = 1 ] && open "$APP"
"#;

const LINUX_INSTALL: &str = r#"
fail() { echo "$1" > "$NOTICE"; [ "$RELAUNCH" = 1 ] && nohup "$APP" >/dev/null 2>&1 & exit 1; }
while kill -0 "$APP_PID" 2>/dev/null; do sleep 0.2; done
staging=$(mktemp -d) || fail "Couldn't make a folder to unpack the update."
tar -xzf "$ARCHIVE" -C "$staging" || fail "Couldn't unpack the update."
new="$staging/sm64-online"
[ -x "$new" ] || fail "The update has no sm64-online in it."
rm -f "$APP.old"
mv "$APP" "$APP.old" || fail "Couldn't move $APP aside."
if mv "$new" "$APP"; then
    rm -rf "$APP.old" "$staging" "$ARCHIVE"
else
    mv "$APP.old" "$APP"
    fail "Couldn't put the update in place."
fi
[ "$RELAUNCH" = 1 ] && nohup "$APP" >/dev/null 2>&1 &
"#;

const WINDOWS_INSTALL: &str = r#"
param($AppPid, $Archive, $App, $Notice, $Relaunch)
function Fail($why) { Set-Content -Path $Notice -Value $why; if ($Relaunch -eq '1') { Start-Process $App }; exit 1 }
Wait-Process -Id $AppPid -ErrorAction SilentlyContinue
$staging = Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid())
try { Expand-Archive -Path $Archive -DestinationPath $staging -ErrorAction Stop } catch { Fail "Couldn't unpack the update." }
$new = Join-Path $staging 'sm64-online.exe'
if (-not (Test-Path $new)) { Fail "The update has no sm64-online.exe in it." }
$old = "$App.old"
if (Test-Path $old) { Remove-Item -Force $old }
# Windows can't move a program that's still open; retry while it closes
for ($i = 0; $i -lt 50; $i++) { try { Rename-Item -Path $App -NewName (Split-Path $old -Leaf) -ErrorAction Stop; break } catch { Start-Sleep -Milliseconds 200 } }
if (Test-Path $App) { Fail "Couldn't move $App aside." }
try { Move-Item -Path $new -Destination $App -ErrorAction Stop } catch { Rename-Item -Path $old -NewName (Split-Path $App -Leaf); Fail "Couldn't put the update in place." }
Remove-Item -Recurse -Force $old, $staging, $Archive -ErrorAction SilentlyContinue
if ($Relaunch -eq '1') { Start-Process $App }
"#;

/// Starts a detached script that waits for this process to exit, replaces `install` with the build in
/// `archive`, and (if `relaunch`) reopens it.
pub fn install_after_exit(archive: &Path, install: &Path, relaunch: bool) -> Result<(), String> {
    install_after(std::process::id(), archive, install, relaunch).map_err(|e| format!("starting the update installer: {e}"))
}

fn install_after(pid: u32, archive: &Path, install: &Path, relaunch: bool) -> std::io::Result<()> {
    let work = std::env::temp_dir().join("sm64-online-update");
    std::fs::create_dir_all(&work)?;
    // Nobody sees the script run; keep its output for diagnosing failures.
    let log = std::fs::File::create(work.join("install.log"))?;
    let relaunch = if relaunch { "1" } else { "0" };
    let mut command = if cfg!(target_os = "windows") {
        let script = work.join("install.ps1");
        std::fs::write(&script, WINDOWS_INSTALL)?;
        let mut c = Command::new("powershell");
        c.args(["-NoProfile", "-ExecutionPolicy", "Bypass", "-File"]).arg(script);
        c.arg("-AppPid").arg(pid.to_string()).arg("-Archive").arg(archive);
        c.arg("-App").arg(install).arg("-Notice").arg(failure_notice());
        c.arg("-Relaunch").arg(relaunch);
        c
    } else {
        let script = work.join("install.sh");
        let body = if cfg!(target_os = "macos") { MACOS_INSTALL } else { LINUX_INSTALL };
        std::fs::write(&script, body)?;
        let mut c = Command::new("/bin/sh");
        c.arg(script).env("APP_PID", pid.to_string()).env("ARCHIVE", archive);
        c.env("APP", install).env("NOTICE", failure_notice()).env("RELAUNCH", relaunch);
        c
    };
    command.stdin(Stdio::null()).stdout(log.try_clone()?).stderr(log);
    detach(&mut command);
    command.spawn()?;
    Ok(())
}

#[cfg(unix)]
fn detach(command: &mut Command) {
    use std::os::unix::process::CommandExt;
    // Its own process group, so quitting the app (or its terminal) doesn't stop it.
    command.process_group(0);
}

#[cfg(windows)]
fn detach(command: &mut Command) {
    use std::os::windows::process::CommandExt;
    const DETACHED_PROCESS: u32 = 0x0000_0008;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    command.creation_flags(DETACHED_PROCESS | CREATE_NO_WINDOW);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn versions_compare_numerically_and_skip_prereleases() {
        assert!(is_newer("v0.10.0", "0.9.9"));
        assert!(is_newer("1.0.0", "0.99.99"));
        assert!(!is_newer("v0.1.0", "0.1.0"));
        assert!(!is_newer("v0.0.9", "0.1.0"));
        assert!(!is_newer("v0.2.0-rc.1", "0.1.0"), "pre-releases are never offered");
        assert!(!is_newer("garbage", "0.1.0"));
    }

    fn release_json(tag: &str, assets: &[&str]) -> serde_json::Value {
        let assets: Vec<_> = assets.iter().map(|n| serde_json::json!({"name": n, "browser_download_url": format!("https://x/{n}")})).collect();
        serde_json::json!({"tag_name": tag, "prerelease": false, "assets": assets})
    }

    #[test]
    fn a_release_needs_this_platform_s_build_and_checksums() {
        let mine = asset_name();
        let json = release_json("v0.4.0", &[mine, "SHA256SUMS", "sm64-online.bps"]);
        let release = parse_release(&json, "0.3.0").unwrap();
        assert_eq!(release.version, "0.4.0");
        assert_eq!(release.asset_url, format!("https://x/{mine}"));

        // tools/release.sh's release with only the ROM patch, before the builds are added.
        assert_eq!(parse_release(&release_json("v0.4.0", &["sm64-online.bps"]), "0.3.0"), None, "no build yet");
        assert_eq!(parse_release(&release_json("v0.4.0", &[mine]), "0.3.0"), None, "no checksums");
        assert_eq!(parse_release(&json, "0.4.0"), None, "not newer");
    }

    #[test]
    fn checksums_are_looked_up_by_file_name() {
        let sums = "aaa  sm64-online-windows-x64.zip\nbbb *sm64-online-macos-arm64.zip\n";
        assert_eq!(expected_hash(sums, "sm64-online-macos-arm64.zip"), Some("bbb"));
        assert_eq!(expected_hash(sums, "sm64-online-windows-x64.zip"), Some("aaa"));
        assert_eq!(expected_hash(sums, "other.zip"), None);
    }

    /// Runs `install_after` against a stand-in for the app that exits after a moment, and waits for
    /// `installed` to read "new" with `old` gone.
    #[cfg(target_os = "macos")]
    fn install_and_wait(archive: &Path, install: &Path, installed: &Path, old: &Path) {
        let mut running = Command::new("sleep").arg("1").spawn().unwrap();
        install_after(running.id(), archive, install, false).unwrap();
        assert_eq!(std::fs::read_to_string(installed).unwrap(), "old", "waits for exit");
        running.wait().unwrap();
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(10);
        while std::fs::read_to_string(installed).unwrap_or_default() != "new" || old.exists() {
            assert!(std::time::Instant::now() < deadline, "update wasn't installed");
            std::thread::sleep(std::time::Duration::from_millis(100));
        }
    }

    #[cfg(target_os = "macos")]
    #[test]
    #[ignore = "runs the real install script; -- --ignored"]
    fn install_script_swaps_the_app_after_the_process_exits() {
        let dir = std::env::temp_dir().join(format!("sm64-online-install-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let app = dir.join("SM64 Splitscreen Online.app");
        std::fs::create_dir_all(&app).unwrap();
        std::fs::write(app.join("version"), "old").unwrap();
        // The update: the zipped app with a new version file.
        let new = dir.join("new/SM64 Splitscreen Online.app");
        std::fs::create_dir_all(&new).unwrap();
        std::fs::write(new.join("version"), "new").unwrap();
        let archive = dir.join("update.zip");
        let zipped = Command::new("ditto").args(["-c", "-k", "--keepParent"]).arg(&new).arg(&archive).status().unwrap();
        assert!(zipped.success());
        install_and_wait(&archive, &app, &app.join("version"), &dir.join("SM64 Splitscreen Online.app.old"));
        std::fs::remove_dir_all(&dir).ok();
    }

    /// The Linux script, which runs anywhere with sh and tar.
    #[cfg(unix)]
    #[test]
    #[ignore = "runs the real install script; -- --ignored"]
    fn linux_install_script_swaps_the_program_after_the_process_exits() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("sm64-online-install-test-linux-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("new")).unwrap();
        // The program, beside a file of the player's that the update leaves alone.
        let program = dir.join("sm64-online");
        std::fs::write(&program, "old").unwrap();
        std::fs::write(dir.join("notes.txt"), "mine").unwrap();
        // The update: the program alone in a tarball, as GitHub Actions makes it.
        let new = dir.join("new/sm64-online");
        std::fs::write(&new, "new").unwrap();
        std::fs::set_permissions(&new, std::fs::Permissions::from_mode(0o755)).unwrap();
        let archive = dir.join("update.tar.gz");
        let packed = Command::new("tar").arg("-czf").arg(&archive).arg("-C").arg(dir.join("new")).arg("sm64-online").status().unwrap();
        assert!(packed.success());

        // Its own copy of the script: install_after's folder is shared with the macOS test.
        let mut running = Command::new("sleep").arg("1").spawn().unwrap();
        std::fs::write(dir.join("install.sh"), LINUX_INSTALL).unwrap();
        let started = Command::new("/bin/sh")
            .arg(dir.join("install.sh"))
            .env("APP_PID", running.id().to_string())
            .env("ARCHIVE", &archive)
            .env("APP", &program)
            .env("NOTICE", dir.join("notice.txt"))
            .env("RELAUNCH", "0")
            .spawn()
            .unwrap();
        assert_eq!(std::fs::read_to_string(&program).unwrap(), "old", "waits for exit");
        running.wait().unwrap();
        let output = started.wait_with_output().unwrap();
        assert!(output.status.success(), "{output:?}");
        assert_eq!(std::fs::read_to_string(&program).unwrap(), "new");
        assert_eq!(std::fs::read_to_string(dir.join("notes.txt")).unwrap(), "mine");
        assert!(!dir.join("sm64-online.old").exists());
        assert!(std::fs::metadata(&program).unwrap().permissions().mode() & 0o111 != 0, "still a program");
        std::fs::remove_dir_all(&dir).ok();
    }
}
