# Installing tools

[Docs index](index.md) · [Setup](setup.md)

*ccb-setup-tools*

## Quick path

- Run `ccb setup`.
- Answer the prompts.
- A good run ends with `toolchain check: ok`, then `SDK ready`.
- Nothing else to install by hand.

## Rules that apply to every tool

*ccb-setup-rules*

- Precedence, highest first: `[sdk]` key, env var, SDK default, runnable copy on PATH.
- Empty env value counts as unset.
- Broken candidate: warns (`CCB-W2009`, naming the source and the path) and falls back to the next candidate. Never silent.
- Same rule for `JAVA_HOME` java (older than 17 or cannot run) and `KOTLIN_HOME` / `[sdk] kotlin_home` kotlinc (not 2.x or cannot run): the PATH copy is tried next.
- Prompts: `--yes` installs without asking. On a TTY, setup asks once. No TTY and no `--yes`: setup skips the install and says so. Exception: the JDK aborts setup instead of skipping.
- `--upgrade` reinstalls setup-managed tools only. Never touches user-managed tools. Never bumps config-pinned versions. Implies `--yes`.

## Installing a missing JDK

*ccb-setup-jdk*

**When it runs:** No JDK 17+ resolves.

**What it does:**

- Installs OpenJDK 17 with the platform package manager:

| Platform | Installer |
| -------- | --------- |
| Termux (detected via `$PREFIX/bin/pkg`) | `pkg install -y openjdk-17` |
| Regular Linux | `apt-get` (Debian/Ubuntu, `openjdk-17-jdk`), `dnf`/`yum` (`java-17-openjdk-devel`), `pacman` (`jdk17-openjdk`), `zypper` (`java-17-openjdk-devel`), or `apk` (`openjdk17`) — whichever is on PATH |
| Anything else, or no installer found | Plain manual-install message (install a JDK 17+, set `JAVA_HOME` or put `java` on PATH), exit 3 |

- Not running as root: runs under `sudo` if available.
- Without root or sudo there is no usable installer, and setup reports that.
- After installing, setup re-resolves `java` and fails if still not found.
- When `JAVA_HOME` is unset, setup also points it at the resolved JDK for its own sdkmanager invocations: Termux's `$PREFIX/lib/jvm/java-17-openjdk` when present, else the `java` path's parent of `bin/`.

**What it asks you:** On a TTY: `Install OpenJDK 17 via \<installer\>? [y/N]`. Installs only on `y`/`yes`.

**If it fails:**

- Any other answer aborts setup.
- No TTY and no `--yes`: setup aborts and tells you to run it in a terminal or pass `--yes`.
- A package manager reporting success without delivering a usable JDK is not mistaken for success.

## Installing a missing kotlinc

*ccb-setup-kotlinc*

**When it runs:** No usable kotlinc 2.x resolves (missing, or older).

**What it does:**

- Installs the official Kotlin compiler 2.4.21 into `<sdk-home>/kotlinc`.
- The resolver picks it up as a last resort: after `[sdk] kotlin_home`, `KOTLIN_HOME`, PATH.
- Archive `kotlin-compiler-2.4.21.zip`, from JetBrains' official GitHub release.
- Verified against a pinned SHA-256 before unzipping.
- Needs `unzip` on PATH.
- Non-2.x kotlinc found (e.g. old one on PATH): setup still installs 2.4.21, but warns builds will keep picking the old one until it is removed or `[sdk] kotlin_home` / `KOTLIN_HOME` points at the SDK-home install.
- Overrides: `CCB_KOTLIN_URL` replaces the download source, `CCB_KOTLIN_SHA256` replaces the expected hash.
- Custom URL without custom hash skips checksum verification, with a notice. The pinned hash only applies to the official release.
- `ccb setup --upgrade` reinstalls the setup-managed (SDK-home) kotlinc when it is not the pinned version. A user-managed kotlinc (config, `KOTLIN_HOME`, PATH) is never touched by `--upgrade`, and SDK component versions stay pinned by config. `--upgrade` is not a "newest everything" switch.

**What it asks you:** Nothing. The destination is CCB's own directory, not a system package, so no prompt and no `--yes` needed.

**If it fails:** After installing, setup runs the new `kotlinc -version` and fails if it does not report 2.x.

## Installing the NDK

*ccb-setup-ndk*

**When it runs:** The project declares `[ndk]` with `[sdk] ndk_version`, and `<sdk-home>/ndk/<version>` is missing.

- No `[ndk]`: skipped.
- `[ndk]` but no `ndk_version`: skipped too. It cannot be installed; the build reports the missing version.

**What it does:**

- Installs that revision through sdkmanager (`ndk;<version>`).
- Verifies the directory landed.

**What it asks you:** Nothing.

**If it fails:** Nothing.

## r8

*ccb-setup-r8*

**When it runs:** A minify project runs `ccb setup` with no r8 jar.

**What it does:**

- Installs the official jar 9.5.28 into `<sdk-home>/r8/r8.jar`.
- Verified against a pinned SHA-256.
- r8 does not ship in build-tools. It is distributed via Google's Maven repository (`com.android.tools:r8`).
- Set `[sdk] r8_jar` to a downloaded r8 jar instead (e.g. `r8-9.5.28.jar` from `https://dl.google.com/dl/android/maven2/com/android/tools/r8/`).
- The build picks up the setup-managed copy when `[sdk] r8_jar` is unset. An explicit jar always wins.
- Setup verifies it runs: `java -cp <jar> com.android.tools.r8.R8 --version`. The jar's manifest Main-Class is broken, so the class is invoked explicitly, as the build does.
- Overrides: `CCB_R8_URL` and `CCB_R8_SHA256`, same semantics as the kotlinc ones.
- With `--upgrade`, a setup-managed jar whose hash differs from the pinned one is reinstalled. Custom URLs/hashes are not upgrade-managed.

**What it asks you:** Nothing.

**If it fails:**

- Release builds with `minify = true` and no `r8_jar` (explicit or setup-managed) fail with `CCB-E3014`.
- Minify and `proguard_rules`: see [build.md](build.md#dex-stage-8).

## Host tools (Termux and Linux)

*ccb-setup-host-tools*

**When it runs:** After the SDK steps. SDK's native tools can exist yet not run: on Termux (aarch64) the build-tools `aapt2` and `zipalign` and platform-tools `adb` are x86-64-only.

**What it does:**

- Checks each host tool: runnable SDK copy wins, else runnable copy on PATH wins, else — when no override pins the choice — setup installs the platform package.
- Termux (`$PREFIX/bin/pkg`): `aapt2` and `android-tools` (for adb) from the official repos. `zipalign` from the rendiix repo (below), used only when the official repos have no candidate.
- Regular Linux: `adb` from the distro package manager (`adb` on apt, `android-tools` elsewhere). Same installer detection and sudo rules as the JDK install.
- `aapt2`/`zipalign` on Linux are SDK-native on x86-64 and have no package fix. On aarch64 Linux the final pass warns instead.
- Overrides (`[sdk]` key or `CCB_*` env) pin the choice: setup never installs for an overridden tool.
- After each install setup verifies a runnable copy is on PATH.

**What it asks you:** On a TTY, setup asks once, naming the tools (and the rendiix repo when zipalign needs it). Declining just skips the installs.

**If it fails:**

- Without a TTY and without `--yes`, setup prints a note and continues. Host tools are best effort, unlike the JDK, which setup cannot proceed without.
- A failed install errors: setup promised it.

### Third-party Termux repos (rendiix)

*ccb-setup-rendiix*

**When it runs:** Setup needs `zipalign` on Termux. Official Termux repos do not carry `zipalign`.

**What it does:**

- First checks `apt-cache policy zipalign`. A candidate means the official (or an already-added) repo carries it, and setup installs directly.
- Only when there is no candidate does setup add the rendiix repo, then install `zipalign` from it:
  - List file `$PREFIX/etc/apt/sources.list.d/rendiix.list`: `deb https://rendiix.github.io android-tools termux`.
  - Key `https://rendiix.github.io/rendiix.gpg` into `$PREFIX/etc/apt/trusted.gpg.d/`.
  - Then `apt update`.
- Adding the repo is idempotent: an existing list file skips the whole add.
- A failed add removes the list file again, so a retry redoes it.

**What it asks you:** The prompt names rendiix before anything is added. Trust note: rendiix is a third-party repo with a self-asserted key, not an official Termux source.

**If it fails:** Nothing.

## Custom tool paths

*ccb-setup-custom-paths*

`aapt2`, `zipalign`, and `adb` do not have to come from the SDK.

**When it runs:** Every build, install, and run. Resolution happens on each use, not once at setup.

**What it does:**

- Set the path in `ccb.toml`:

```toml
[sdk]
aapt2 = "/path/to/aapt2"
zipalign = "/path/to/zipalign"
adb = "/path/to/adb"
```

- Or set the env vars `CCB_AAPT2`, `CCB_ZIPALIGN`, `CCB_ADB`.
- Precedence, highest first:
  1. `[sdk]` key.
  2. Env var.
  3. SDK default: `<sdk-home>/build-tools/<version>/<tool>` for aapt2/zipalign, `<sdk-home>/platform-tools/adb` for adb.
  4. Runnable copy on PATH.
- Relative values are used as written: relative to the working directory when the tool runs, not the project root, not the SDK home.

**What it asks you:** Nothing. Custom paths never prompt.

**If it fails:**

- A broken candidate warns (`CCB-W2009`, naming the source and the path) and falls back to the next candidate.
- Broken means missing, not executable, or present but cannot run (wrong architecture).
- Only when no candidate anywhere is usable does the resolve fail with `CCB-E2009`.
- Warnings print on stderr in text and `--json` mode (`{"event":"warning",...}` with `--json`). They never count toward `check --warnings-as-errors`.
- `ccb doctor` and `ccb check` print the effective path and its source (`config`, `env`, `default`, or `path`) for aapt2 and zipalign, in text and `--json` output.

Example: on Termux (aarch64), the SDK's build-tools `aapt2` is an x86-64-only binary that cannot run natively, while the Termux package `aapt2` runs natively.

```toml
[sdk]
aapt2 = "/data/data/com.termux/files/usr/bin/aapt2"
```

Or `CCB_AAPT2=$PREFIX/bin/aapt2` in the shell — or just install the Termux package and let the PATH fallback pick it up. TOML values are not shell-expanded.

Note: "runnable" is proved by spawning the tool (`aapt2 version`, `adb version`, `zipalign` with no arguments; any exit except 127 counts).

## Download cache

*ccb-setup-download-cache*

**When it runs:** Every pinned download: cmdline-tools, kotlinc, r8.

**What it does:**

- Caches under `$XDG_CACHE_HOME/ccb/downloads` (else `~/.cache/ccb/downloads`).
- Keyed by URL basename. Reused when the cached copy's hash matches.
- The ~250MB of setup downloads is fetched once per version, even across SDK homes.
- Partial download resumes on the next run (`curl -C -`). A server that rejects ranges falls back to a fresh download.
- Unpinned downloads and `file://` URLs are never cached.
- When no cache directory is available, setup downloads directly and still verifies the hash.

**What it asks you:** Nothing.

**If it fails:** Nothing.
