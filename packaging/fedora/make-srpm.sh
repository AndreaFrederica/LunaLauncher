#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source_mode="${LUNALAUNCHER_SRPM_SOURCE_MODE:-git}"
case "$source_mode" in
    git|worktree) ;;
    *) echo "Unknown SRPM source mode: $source_mode" >&2; exit 1 ;;
esac
output_dir="${1:-$repo_root/dist/fedora}"
mkdir -p "$output_dir"
topdir="$(cd "$output_dir" && pwd)/rpmbuild"
staging_dir="$(mktemp -d /tmp/lunalauncher-srpm.XXXXXX)"
trap 'rm -rf "$staging_dir"' EXIT
source_tree="$staging_dir/source"
mkdir -p "$source_tree"

# Copy only indexed and non-ignored files, never entire submodule directories.
copy_worktree() {
    local root="$1" dest="$2" path
    git -C "$root" ls-files -z --cached --others --exclude-standard |
        while IFS= read -r -d '' path; do
            [[ -f "$root/$path" || -L "$root/$path" ]] || continue
            [[ "$root/$path" != "$topdir/"* ]] || continue
            mkdir -p "$dest/$(dirname -- "$path")"
            cp -a -- "$root/$path" "$dest/$path"
        done
}

if [[ "$source_mode" == worktree ]]; then
    copy_worktree "$repo_root" "$source_tree"
    git -C "$repo_root" ls-files --stage -z > "$staging_dir/entries"
else
    revision="$(git -C "$repo_root" rev-parse HEAD)"
    git -C "$repo_root" archive "$revision" | tar -x -C "$source_tree"
    git -C "$repo_root" ls-tree -rz "$revision" > "$staging_dir/entries"
fi

while IFS= read -r -d '' entry; do
    [[ "$entry" == '160000 '* ]] || continue
    path="${entry#*$'\t'}"
    module="$repo_root/$path"
    if [[ ! -e "$module/.git" ]]; then
        case "$path" in
            libraries/libnbtplusplus|libraries/quickjs-ng|libraries/qtermwidget)
                echo "Required submodule is not initialized: $path" >&2
                exit 1 ;;
        esac
        echo "Skipping unavailable optional submodule: $path" >&2
        continue
    fi
    mkdir -p "$source_tree/$path"
    if [[ "$source_mode" == worktree ]]; then
        copy_worktree "$module" "$source_tree/$path"
    else
        sha="${entry%%$'\t'*}"
        git -C "$module" archive "${sha##* }" | tar -x -C "$source_tree/$path"
    fi
done < "$staging_dir/entries"

# Read the spec and version from the same snapshot as the packaged sources.
spec_file="$source_tree/packaging/fedora/lunalauncher.spec"
version="$(awk '/^Version:/ { print $2; exit }' "$spec_file")"
[[ -n "$version" ]] || { echo "Missing RPM version" >&2; exit 1; }
archive_name="lunalauncher-${version}"
mkdir -p "$topdir"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}

cmake_major="$(sed -n 's/^set(Launcher_VERSION_MAJOR \([0-9][0-9]*\)).*/\1/p' "$source_tree/CMakeLists.txt" | head -n 1)"
cmake_minor="$(sed -n 's/^set(Launcher_VERSION_MINOR \([0-9][0-9]*\)).*/\1/p' "$source_tree/CMakeLists.txt" | head -n 1)"
cmake_patch="$(sed -n 's/^set(Launcher_VERSION_PATCH \([0-9][0-9]*\)).*/\1/p' "$source_tree/CMakeLists.txt" | head -n 1)"
cmake_version=""
if [[ -n "$cmake_major" && -n "$cmake_minor" && -n "$cmake_patch" ]]; then
    cmake_version="${cmake_major}.${cmake_minor}.${cmake_patch}"
fi

if [[ -n "$cmake_version" && "$cmake_version" != "$version" ]]; then
    echo "Version mismatch: spec=$version, CMakeLists.txt=$cmake_version" >&2
    exit 1
fi

cp "$spec_file" "$topdir/SPECS/"
mv "$source_tree" "$staging_dir/$archive_name"
tar -C "$staging_dir" -czf "$topdir/SOURCES/${archive_name}.tar.gz" "$archive_name"

rpmbuild -bs "$topdir/SPECS/lunalauncher.spec" --define "_topdir $topdir"

echo "Source archive: $topdir/SOURCES/${archive_name}.tar.gz"
echo "SRPM: $(find "$topdir/SRPMS" -maxdepth 1 -name '*.src.rpm' | head -n 1)"
