# Building and releasing this fork

Use the [project branch](https://github.com/qygh/mtr/tree/wsl1-termux) and [platform workflow](https://github.com/qygh/mtr/actions/workflows/win32-packet.yml). A release is tied to a single tested commit. Keep a clean, unconfigured source checkout for the cross-builds. Use a separate checkout for in-tree Linux regression tests.

## Versions and inputs

- `.tarball-version` supplies the version to Git builds and to `make dist-gzip`. For `0.96-rootless.2` the annotated tag is `v0.96-rootless.2` and the Termux Debian version is `0.96+rootless.2`. Increment the suffix together with NEWS, release notes, installer links and the `Makefile.am` distribution list.
- The WSL1 frontend uses an x86-64 Debian 11 sysroot with glibc 2.31 and ncursesw 6. The native Windows helper is built with the x64 MSVC toolchain and Windows SDK on Windows Server 2022. The workflow also tests the helper on Server 2025.
- The Termux builds use Android NDK r27d (`27.3.13750724`) for API 24 on Linux x86-64. Install with `sdkmanager 'ndk;27.3.13750724'` or point `ANDROID_NDK_HOME` at the unpacked NDK. Use the SDK's pinned revision for release builds.
- `packaging/release/fetch-debs.sh` verifies the hashes in `debian.sha256` and `termux.sha256` in the same directory. It caches verified files by basename under `$MTR_RELEASE_CACHE/debian` and `$MTR_RELEASE_CACHE/termux` when configured. If a mirror drops an input, recover the exact verified package from a cache or update the manifest after checking the signed repository index and rerunning the tests. Avoid committing binary dependencies.

## Rebuild the archives

Install the [Linux build prerequisites](portability.md#linux-regression-commands), GNU tar, binutils, curl, ca-certificates, dpkg-dev, gzip, xz-utils, zip and unzip. In a clean Git checkout on an x86-64 Linux builder run

```sh
export MTR_RELEASE_CACHE="$HOME/.cache/mtr-release"
export SOURCE_DATE_EPOCH="$(git log -1 --format=%ct)"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/27.3.13750724"
bash packaging/wsl1/build.sh frontend --test-image
bash packaging/termux/build-packages.sh packages
```

Omit `--test-image` when the disposable WSL1 root filesystem is unnecessary. Use the [Windows helper build instructions](wsl1-native-helper.md#build-and-run) on the same revision and transfer the resulting MSVC executable into `build-win32/` on the builder. Run the platform acceptance tests on the actual outputs. For CI details see [the workflow](https://github.com/qygh/mtr/blob/wsl1-termux/.github/workflows/win32-packet.yml), [WSL1 acceptance](wsl1-native-helper.md#acceptance) and [Termux acceptance](termux-rootless.md#acceptance).

```sh
bash packaging/release/bundle.sh frontend build-win32/mtr-packet-win32.exe packages dist
(cd dist && sha256sum --check SHA256SUMS)
```

Use a fresh output directory. The bundler prepares the source from `git archive HEAD`, runs Autotools, builds the distribution tarball, verifies the frontend version and IP information support, checks both Debian package versions and writes `REVISION` to the WSL1 bundle and helper ZIP. Uncommitted changes are excluded from the source archive. Only the five named files and `SHA256SUMS` belong in the release. Test root filesystems, resolver libraries, runner artifacts and logs stay out. Compiler and archive metadata can vary across builders.

## Publish on qygh/mtr

The commands below describe the maintainer procedure for a **new** version. Never move an existing published tag for a documentation change. Use an account with permission to push to the fork and manage releases. The GitHub CLI should already be authenticated. Keep credentials out of commands, scripts and logs.

1. Commit the intended changes, notes and version on `wsl1-termux`. Verify a clean worktree, push that branch explicitly to the fork, then check **Test compilation** and **WSL1 and Termux builds** at that commit. Check that the tag and release do not already exist. The fork's default branch may differ from this development branch.

```sh
repo=qygh/mtr
remote=https://github.com/qygh/mtr.git
tag="v$(cat .tarball-version)"
sha=$(git rev-parse HEAD)
test "$(git branch --show-current)" = wsl1-termux
test -z "$(git status --porcelain)"
git push "$remote" HEAD:refs/heads/wsl1-termux
gh run list --repo "$repo" --commit "$sha"
git ls-remote "$remote" "refs/tags/$tag"
gh release list --repo "$repo"
```

2. After both branch workflows pass, create a draft **before** pushing the annotated tag. The draft allows the tag workflow to attach assets without publishing them.

```sh
gh release create "$tag" --repo "$repo" --draft --target "$sha" \
    --title "MTR $(cat .tarball-version) for WSL1 and Termux" \
    --notes-file "docs/releases/$tag.md"
git tag -a "$tag" "$sha" -m "MTR $(cat .tarball-version) for WSL1 and Termux"
git push "$remote" "refs/tags/$tag"
gh run list --repo "$repo" --branch "$tag"
```

3. Wait for both **tag** runs. The platform workflow builds and tests the packages, uploads `release-files` and runs `stage-draft`. Only the final job on a matching fork tag receives `contents: write`. It verifies checksums and uploads the six files to a matching draft. It cannot publish through the upload step or replace an existing file. A branch push builds and tests without staging a release. If staging fails, check the draft and job permissions before retrying. To recover a partial upload, compare existing file hashes and use `gh release upload` on only missing files from that exact tag run.

4. Download and check the draft in an empty directory. Confirm the six names, the SHA-256 digests, the commit identity, and the identical helper in both archives. Build the prepared source tarball and rerun the [Linux tests](portability.md#linux-regression-commands). Review the [validation record](portability.md#validation-record) and release notes against the actual results.

```sh
gh release view "$tag" --repo "$repo" --json isDraft,tagName,assets
check=$(mktemp -d)
gh release download "$tag" --repo "$repo" --dir "$check"
(
    set -eu
    cd "$check"
    sha256sum --check SHA256SUMS
    tar -xzf mtr-wsl1-x64.tar.gz
    test "$(cat mtr-wsl1-x64/REVISION)" = "$sha"
    unzip -p mtr-packet-win32-x64.zip mtr-packet-win32.exe | cmp - mtr-wsl1-x64/mtr-packet-win32.exe
    dpkg-deb -f mtr-rootless-aarch64.deb Package Version Architecture
    dpkg-deb -f mtr-rootless-x86_64.deb Package Version Architecture
)
```

5. When the verified draft is ready to become the latest release, publish it, check the public links and repeat the download and checksum verification in a fresh directory.

```sh
gh release edit "$tag" --repo "$repo" --draft=false --latest
gh release view "$tag" --repo "$repo" --json url,isDraft,isPrerelease,tagName,assets
git ls-remote "$remote" refs/heads/wsl1-termux "refs/tags/$tag^{}"
```

6. For a WSL1 release, point the [hosted routed test](wsl1-native-helper.md#hosted-routed-test) at the published URL, SHA-256 digest and revision on the development branch. Check both the reports and the packet counts. Record the run link, environment, firewall requirements and outcome in the [validation record](portability.md#validation-record).

A later branch tip can include more documentation and tests. The annotated tag and release assets continue to identify the exact released source.
