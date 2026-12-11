#!/bin/sh
set -eu

release_base=https://movpushmov.dev/teyra-language/releases
update=false
check=false
for option do
    case $option in
        --update) update=true ;;
        --check) check=true ;;
        *) printf 'Unknown option: %s\n' "$option" >&2; exit 2 ;;
    esac
done

fail() { printf 'Teyra: %s\n' "$*" >&2; exit 1; }
download() {
    curl --proto '=https' --proto-redir '=https' --tlsv1.2 -fsSL --retry 2 "$1" -o "$2"
}

case $(uname -s) in
    Darwin) system=macos ;;
    Linux) system=linux ;;
    CYGWIN*|MINGW*|MSYS*)
        [ "$update" = false ] || fail 'use teyra self-update in Windows'
        exec powershell.exe -NoProfile -NonInteractive -Command \
            "\$file = Join-Path \$env:TEMP ('teyra-install-' + [guid]::NewGuid() + '.ps1'); try { Invoke-WebRequest -UseBasicParsing 'https://movpushmov.dev/teyra-language/install.ps1' -OutFile \$file; & powershell.exe -NoProfile -ExecutionPolicy Bypass -File \$file; exit \$LASTEXITCODE } finally { Remove-Item -LiteralPath \$file -ErrorAction SilentlyContinue }"
        ;;
    *) fail 'unsupported operating system' ;;
esac

case $(uname -m) in
    arm64|aarch64) architecture=arm64 ;;
    x86_64|amd64) architecture=x64 ;;
    *) fail 'unsupported CPU architecture' ;;
esac
# A shell running through Rosetta can still install the native Apple Silicon build.
if [ "$system" = macos ] && [ "$architecture" = x64 ] &&
    [ "$(sysctl -in sysctl.proc_translated 2>/dev/null || true)" = 1 ]; then
    architecture=arm64
fi
platform=$system-$architecture

home=${HOME:?Teyra requires a user home directory}
installed_version=
if [ "$update" = true ]; then
    installed_bin=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
    root=$(CDPATH= cd -- "$installed_bin/../../.." && pwd -P)
    [ -f "$installed_bin/.teyra-install" ] && [ -f "$root/bin-dir" ] || fail 'this installation is not managed by Teyra'
    IFS= read -r bin_dir < "$root/bin-dir"
    installed_version=$(basename -- "$(dirname -- "$installed_bin")")
else
    root=${TEYRA_INSTALL_DIR:-${XDG_DATA_HOME:-$home/.local/share}/teyra}
    bin_dir=${TEYRA_BIN_DIR:-$home/.local/bin}
fi
case $root in /*) ;; *) fail 'the installation directory must be absolute' ;; esac
case $bin_dir in /*) ;; *) fail 'the executable directory must be absolute' ;; esac

if [ "$check" = false ]; then
    mkdir -p -- "$root/versions" "$bin_dir"
    root=$(CDPATH= cd -- "$root" && pwd -P)
    bin_dir=$(CDPATH= cd -- "$bin_dir" && pwd -P)
fi
if [ "$check" = true ]; then
    stage=$(mktemp -d "${TMPDIR:-/tmp}/teyra-check.XXXXXXXX")
else
    stage=$(mktemp -d "$root/.install.XXXXXXXX")
fi
lock=
cleanup() {
    rm -rf -- "$stage"
    if [ -n "$lock" ]; then rmdir -- "$lock"; fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

download "$release_base/preview.txt" "$stage/preview.txt" || fail 'could not read the release preview channel'
[ "$(sed -n '1p' "$stage/preview.txt")" = teyra-preview-v1 ] || fail 'invalid release channel format'
version=$(awk 'NR==2 && NF==2 && $1=="version" {print $2}' "$stage/preview.txt")
printf '%s\n' "$version" | grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+-preview\.[0-9]+$' || fail 'invalid release version'
asset=teyra-$platform.tar.gz
checksum=$(awk -v platform="$platform" -v asset="$asset" '$1==platform && $3==asset && NF==3 {print $2}' "$stage/preview.txt")
printf '%s\n' "$checksum" | grep -Eq '^[0-9a-f]{64}$' || fail "no verified archive for $platform"

if [ "$check" = true ]; then
    if [ "$installed_version" = "$version" ]; then
        printf 'Teyra Release Preview %s is up to date.\n' "$version"
    else
        printf 'Teyra Release Preview %s is available for %s.\n' "$version" "$platform"
    fi
    exit 0
fi

destination=$root/versions/$version
link=$bin_dir/teyra
if [ -L "$link" ]; then
    case $(readlink "$link") in "$root"/versions/*/bin/teyra) ;; *) fail "$link belongs to another installation" ;; esac
elif [ -e "$link" ]; then
    fail "$link already exists and is not a Teyra release link"
fi

# The update lock protects the version directory and the active launcher.
mkdir -- "$root/.update-lock" 2>/dev/null || fail 'another installation is running'
lock=$root/.update-lock
if [ -d "$destination" ]; then
    [ -x "$destination/bin/teyra" ] && [ "$(cat "$destination/bin/.teyra-install")" = "$checksum" ] ||
        fail "the existing $version does not match the release"
else
    download "$release_base/$version/$asset" "$stage/$asset"
    if command -v sha256sum >/dev/null 2>&1; then
        actual=$(sha256sum "$stage/$asset")
    else
        actual=$(shasum -a 256 "$stage/$asset")
    fi
    [ "${actual%% *}" = "$checksum" ] || fail 'download checksum does not match the release'

    # Release archives contain only regular files and directories under bin/.
    tar -tzf "$stage/$asset" > "$stage/entries"
    awk '$0 == "bin" || $0 == "bin/" {next} $0 ~ /^bin\// && $0 !~ /(^|\/)\.\.(\/|$)/ {next} {exit 1}' "$stage/entries" ||
        fail 'invalid path in the release archive'
    tar -tvzf "$stage/$asset" > "$stage/types"
    awk 'substr($0,1,1)!="-" && substr($0,1,1)!="d" {exit 1}' "$stage/types" ||
        fail 'unexpected file type in the release archive'
    mkdir "$stage/unpacked"
    tar -xzf "$stage/$asset" -C "$stage/unpacked"
    [ -x "$stage/unpacked/bin/teyra" ] && [ -f "$stage/unpacked/bin/teyra-update.sh" ] ||
        fail 'the release is missing its executable or updater'
    "$stage/unpacked/bin/teyra" --version
    printf '%s\n' "$checksum" > "$stage/unpacked/bin/.teyra-install"
    mv -- "$stage/unpacked" "$destination"
fi

printf '%s\n' "$bin_dir" > "$stage/bin-dir"
mv -f -- "$stage/bin-dir" "$root/bin-dir"
link_stage=$(mktemp "$bin_dir/.teyra.XXXXXXXX")
rm -- "$link_stage"
ln -s "$destination/bin/teyra" "$link_stage"
mv -f -- "$link_stage" "$link"

append_profile() {
    path=$1
    marker='# Teyra Release Preview'
    if [ -f "$path" ] && grep -Fxq "$marker" "$path"; then return; fi
    printf '\n%s\ncase ":$PATH:" in *":%s:"*) ;; *) export PATH=%s:"$PATH" ;; esac\n' \
        "$marker" "$escaped" "$escaped" >> "$path"
}

case :${PATH:-}: in
    *":$bin_dir:"*) ;;
    *)
        # Quote the path for future shell sessions, including spaces.
        escaped=$(printf "'%s'" "$(printf '%s' "$bin_dir" | sed "s/'/'\\\\''/g")")
        case ${SHELL:-} in
            *zsh)
                zsh_config=${ZDOTDIR:-$home}
                append_profile "$zsh_config/.zprofile"; append_profile "$zsh_config/.zshrc"
                ;;
            *bash)
                if [ -f "$home/.bash_profile" ]; then
                    append_profile "$home/.bash_profile"
                elif [ -f "$home/.bash_login" ]; then
                    append_profile "$home/.bash_login"
                else
                    append_profile "$home/.profile"
                fi
                append_profile "$home/.bashrc"
                ;;
            *fish)
                fish_config=${XDG_CONFIG_HOME:-$home/.config}/fish/conf.d
                mkdir -p "$fish_config"
                fish_path=$(printf '%s' "$bin_dir" | sed "s/[\\\\']/\\\\&/g")
                printf "fish_add_path -- '%s'\n" "$fish_path" > "$fish_config/teyra.fish"
                ;;
            *) append_profile "$home/.profile" ;;
        esac
        printf '%s\n' 'Open a new terminal to use teyra from your PATH.'
        ;;
esac
printf 'Installed Teyra Release Preview %s. Run teyra self-update to update it.\n' "$version"
