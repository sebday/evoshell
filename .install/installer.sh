#!/bin/bash
# To install, run: wget -qO- https://raw.githubusercontent.com/sebday/evoshell/blood/.install/installer.sh | bash

set -euo pipefail

PROJECTS_DIR="${XDG_PROJECTS_DIR:-${HOME}/Projects}"
EVOSHELL_ROOT="${PROJECTS_DIR}/evoshell"
if [[ -d "${HOME}/Projects/evoshell/.git" ]]; then
    EVOSHELL_ROOT="${HOME}/Projects/evoshell"
elif [[ -d "${HOME}/projects/evoshell/.git" ]]; then
    EVOSHELL_ROOT="${HOME}/projects/evoshell"
fi
PROJECTS_DIR="$(dirname "$EVOSHELL_ROOT")"
INSTALL_DIR="${EVOSHELL_ROOT}/.install"
export EVOSHELL_ROOT PROJECTS_DIR

log() {
    echo "--- $1 ---"
}

# Install script dependencies
install_dependencies() {
    log "Installing script dependencies..."
    sudo pacman -Syu --noconfirm git base-devel curl jq fuse3
}

# Clone the dotfiles repository and set it up.
clone_dotfiles() {
    if [[ -d "${EVOSHELL_ROOT}/.git" ]]; then
        log "evoshell already present at ${EVOSHELL_ROOT}"
        return 0
    fi
    log "Cloning evoshell into ${EVOSHELL_ROOT}..."
    mkdir -p "$(dirname "$EVOSHELL_ROOT")"
    git clone https://github.com/sebday/evoshell.git "$EVOSHELL_ROOT"
}

clone_companion_repo() {
    local name="$1"
    local url="$2"
    local dest="${3:-${PROJECTS_DIR}/${name}}"
    if [[ -d "${dest}/.git" ]]; then
        log "${name} already present at ${dest}"
        return 0
    fi
    log "Cloning ${name} into ${dest}..."
    mkdir -p "$(dirname "$dest")"
    git clone "$url" "$dest"
}

# Install yay, an AUR helper.
install_yay() {
    log "Installing AUR helper (yay)..."
    local original_dir=$PWD
    local temp_build_dir
    temp_build_dir=$(mktemp -d)
    cd "$temp_build_dir"
    git clone https://aur.archlinux.org/yay.git .
    makepkg -si --noconfirm
    cd "$original_dir"
    rm -rf "$temp_build_dir"
}

# Steam and the 32-bit Vulkan driver live in multilib.
enable_multilib() {
    log "Enabling the multilib repository..."
    sudo sed -i '/^#\[multilib\]/,+1 s/^#//' /etc/pacman.conf
    sudo pacman -Sy --noconfirm
}

# Install packages from the official Arch repositories using pacman.
# Lines in packages.txt that are not in the official repos (e.g. AUR-only brave-bin) are skipped.
install_pacman_packages() {
    enable_multilib
    log "Updating system and installing pacman packages from packages.txt..."
    local sync_packages=()
    local skipped_packages=()
    local pkg
    while IFS= read -r pkg; do
        [[ -z "$pkg" ]] && continue
        pkg="${pkg%%[[:space:]]*}"
        if pacman -Si "$pkg" &>/dev/null; then
            sync_packages+=("$pkg")
        else
            skipped_packages+=("$pkg")
        fi
    done < <(grep -vE '^#|^$' "${INSTALL_DIR}/packages.txt" | awk '{print $1}')
    if ((${#skipped_packages[@]})); then
        log "Skipping pacman names not in the official repos: ${skipped_packages[*]}"
    fi
    sudo pacman -Syu --noconfirm "${sync_packages[@]}"
}

# Configure greetd for automatic login (wrapper waits for network then starts Hyprland).
configure_greetd() {
    log "Configuring greetd for autologin..."
    local user greet_cmd
    user=$(whoami) || { echo "Failed to get username"; exit 1; }
    greet_cmd="$HOME/.local/bin/hypr-greetd"
    cat <<EOT | sudo tee /etc/greetd/config.toml > /dev/null
[terminal]
vt = 1

[default_session]
command = "$greet_cmd"
user = "$user"

[initial_session]
command = "$greet_cmd"
user = "$user"
EOT
    sudo systemctl enable greetd
    local pam=/etc/pam.d/greetd
    if [[ ! -f "$pam" ]]; then
        sudo tee "$pam" >/dev/null <<'EOF'
#%PAM-1.0

auth       include      system-local-login
account    include      system-local-login
password   include      system-local-login
session    include      system-local-login
EOF
    fi
    if ! grep -q 'pam_gnome_keyring.so' "$pam" 2>/dev/null; then
        printf '%s\n' 'auth       optional     pam_gnome_keyring.so' | sudo tee -a "$pam" >/dev/null
        printf '%s\n' 'session    optional     pam_gnome_keyring.so auto_start' | sudo tee -a "$pam" >/dev/null
    fi
}

# Install packages from the AUR using yay
install_aur_packages() {
    log "Installing AUR packages from packages-aur.txt..."
    local -a aur_packages=()
    local pkg
    while IFS= read -r pkg; do
        [[ -z "$pkg" ]] && continue
        aur_packages+=("$pkg")
    done < <(grep -vE '^#|^$' "${INSTALL_DIR}/packages-aur.txt")
    ((${#aur_packages[@]})) || return 0
    yay -Sy --noconfirm "${aur_packages[@]}"
}

# Configure evotheme serve for browser theme hot-reloading
configure_evotheme_server() {
    local user
    user=$(whoami)
    # Enable lingering for the user to run services at boot without login.
    log "Enabling user lingering for $user..."
    sudo loginctl enable-linger "$user"

    # Enable the user service.
    log "Enabling evotheme user service..."
    systemctl --user daemon-reload
    systemctl --user enable --now evotheme.service
}

# Configure networking with systemd-networkd.
configure_networking() {
    log "Enabling systemd-networkd..."
    sudo systemctl enable systemd-networkd
}

# Configure network time synchronization.
configure_timesync() {
    log "Enabling systemd-timesyncd..."
    sudo systemctl enable systemd-timesyncd
}

# Pipewire uses rtkit for realtime scheduling. The limits package creates the
# realtime group; membership is what actually grants the user those limits.
configure_realtime() {
    log "Enabling realtime audio..."
    sudo systemctl enable rtkit-daemon.service
    local user
    user=$(whoami)
    if ! id -nG "$user" | tr ' ' '\n' | grep -qx realtime; then
        sudo usermod -aG realtime "$user"
    fi
}

# iwd lets the network group talk to the Wi-Fi daemon. Without that membership
# the bar panel reports that no adapter is present.
configure_network_group() {
    log "Allowing this user to manage Wi-Fi..."
    local user
    user=$(whoami)
    if getent group network >/dev/null && ! id -nG "$user" | tr ' ' '\n' | grep -qx network; then
        sudo usermod -aG network "$user"
    fi
}

install_hypr_bin() {
    log "Installing hypr bin scripts..."
    local local_bin="${HOME}/.local/bin"
    mkdir -p "$local_bin"
    for script in hypr-greetd hypr-launch; do
        if [[ -x "${INSTALL_DIR}/bin/${script}" ]]; then
            install -m 755 "${INSTALL_DIR}/bin/${script}" "${local_bin}/${script}"
        fi
    done
}

# Install Blood toolchain pinned in workspace.blood (verified against release SHA256SUMS.txt).
install_blood_toolchain() {
    local ver arch asset url sums_url root tc_dir tmp
    ver="$(sed -n 's/^[[:space:]]*toolchain:[[:space:]]*"\([^"]*\)".*/\1/p' "${EVOSHELL_ROOT}/workspace.blood" | head -n 1)"
    ver="${ver:-0.0.26}"
    case "$(uname -m)" in
        x86_64)  arch="linux-x86_64" ;;
        aarch64) arch="linux-arm64" ;;
        *)       echo "Unsupported architecture for Blood toolchain: $(uname -m)" >&2; exit 1 ;;
    esac

    root="${HOME}/.blood"
    tc_dir="${root}/toolchains/v${ver}"
    export PATH="${root}/bin:${PATH}"

    if [[ -x "${tc_dir}/blood" ]]; then
        log "Blood v${ver} already installed at ${tc_dir}"
        mkdir -p "${root}/bin"
        ln -sfn "toolchains/v${ver}" "${root}/default"
        ln -sfn "../default/blood" "${root}/bin/blood"
        [[ -x "${tc_dir}/blood-dev" ]] && ln -sfn "../default/blood-dev" "${root}/bin/blood-dev"
        return 0
    fi

    asset="blood-${ver}-${arch}.tar.gz"
    url="https://github.com/anomalyco/blood/releases/download/v${ver}/${asset}"
    sums_url="https://github.com/anomalyco/blood/releases/download/v${ver}/SHA256SUMS.txt"

    log "Installing Blood v${ver} (${arch})..."
    tmp="$(mktemp -d)"
    curl -fsSL --retry 3 "$url" -o "${tmp}/${asset}"
    curl -fsSL --retry 3 "$sums_url" -o "${tmp}/SHA256SUMS.txt"
    (
        cd "$tmp"
        grep "  ${asset}\$" SHA256SUMS.txt | sha256sum -c -
    )

    mkdir -p "${tc_dir}" "${root}/bin"
    tar -xzf "${tmp}/${asset}" -C "${tc_dir}"
    rm -rf "$tmp"

    ln -sfn "toolchains/v${ver}" "${root}/default"
    ln -sfn "../default/blood" "${root}/bin/blood"
    [[ -x "${tc_dir}/blood-dev" ]] && ln -sfn "../default/blood-dev" "${root}/bin/blood-dev"
}

# Install wgpu-native v29.0.1.1 into /usr/local for GPU Blood apps (evobar, evodesk).
install_wgpu_native() {
    local wgpu_ver="29.0.1.1"
    if [[ -f /usr/local/lib/libwgpu_native.so && -f /usr/local/include/webgpu/wgpu.h ]]; then
        log "wgpu-native already installed in /usr/local"
        return 0
    fi
    local arch_tag
    case "$(uname -m)" in
        x86_64)  arch_tag="linux-x86_64" ;;
        aarch64) arch_tag="linux-aarch64" ;;
        *)       echo "Unsupported architecture for wgpu-native: $(uname -m)" >&2; exit 1 ;;
    esac
    local url="https://github.com/gfx-rs/wgpu-native/releases/download/v${wgpu_ver}/wgpu-${arch_tag}-release.zip"
    log "Installing wgpu-native v${wgpu_ver} into /usr/local..."
    local tmp
    tmp="$(mktemp -d)"
    curl -fsSL --retry 3 "$url" -o "${tmp}/wgpu.zip"
    unzip -q "${tmp}/wgpu.zip" -d "${tmp}/out"
    sudo install -d /usr/local/lib /usr/local/include/webgpu
    sudo install -m 0755 "${tmp}/out/lib/libwgpu_native.so" /usr/local/lib/libwgpu_native.so
    sudo install -m 0644 "${tmp}/out/include/webgpu/webgpu.h" /usr/local/include/webgpu/webgpu.h
    sudo install -m 0644 "${tmp}/out/include/webgpu/wgpu.h" /usr/local/include/webgpu/wgpu.h
    sudo ldconfig
    rm -rf "$tmp"
}

# Install Clang 19+ wrapper that strips -fno-gnu-inline-asm for pkg/ui Blood builds.
install_blood_cc() {
    local cc_dir="${HOME}/.local/libexec"
    local cc_bin="${cc_dir}/blood-cc"
    mkdir -p "$cc_dir"
    cat >"$cc_bin" <<'EOF'
#!/bin/sh
args=""
for a in "$@"; do
    if [ "$a" != "-fno-gnu-inline-asm" ]; then
        args="$args
$a"
    fi
done
# Preserve argument boundaries.
set --
while IFS= read -r a; do
    [ -n "$a" ] || continue
    set -- "$@" "$a"
done <<INNER_EOF
$args
INNER_EOF
exec /usr/bin/clang "$@"
EOF
    chmod 755 "$cc_bin"
    export BLOOD_CC="$cc_bin"
}

# Compile all evoshell Blood release binaries and C desktop bridges into .build/.
build_evoshell() {
    log "Building evoshell Blood binaries and C desktop bridges..."
    export PATH="${HOME}/.blood/bin:${PATH}"
    unset BLOOD_CC
    mkdir -p "${EVOSHELL_ROOT}/.build"
    (
        cd "$EVOSHELL_ROOT"
        unset BLOOD_CC
        blood pkg fetch || true
        local entry target out
        for entry in \
            "bar.main:evobar" \
            "overlays.main:evodesk" \
            "lock.main:evolock" \
            "evoctl.main:evoctl" \
            "evocollect.main:evocollect" \
            "evotheme.main:evotheme" \
            "evodash.main:evodash" \
            "evopanel.main:evopanel" \
            "evorun.main:evorun" \
            "evoplayer.main:evoplayer" \
            "evotop.main:evotop"
        do
            target="${entry%%:*}"
            out="${entry#*:}"
            log "blood build ${target} -> .build/${out}"
            blood build --release --lto thin "$target" -o ".build/${out}.tmp"
            mv -f ".build/${out}.tmp" ".build/${out}"
        done

        clang -std=c23 -O2 -Wall -Wextra -Werror bridges/clip_bridge.c bridges/clip_store.c bridges/protocols/ext-data-control-v1-protocol.c \
            -Ibridges/protocols -o .build/evo-clip-bridge.tmp $(pkg-config --cflags --libs wayland-client)
        mv -f .build/evo-clip-bridge.tmp .build/evo-clip-bridge

        clang -O2 -Wall -Wextra -Werror bridges/idle_bridge.c bridges/protocols/ext-idle-notify-v1-protocol.c \
            -Ibridges/protocols -o .build/evo-idle-bridge.tmp $(pkg-config --cflags --libs wayland-client)
        mv -f .build/evo-idle-bridge.tmp .build/evo-idle-bridge

        clang -O2 -Wall -Wextra -Werror bridges/notify_bridge.c \
            -o .build/evo-notify-bridge.tmp $(pkg-config --cflags --libs dbus-1)
        mv -f .build/evo-notify-bridge.tmp .build/evo-notify-bridge

        clang -O2 -Wall -Wextra -Werror bridges/polkit_bridge.c \
            -o .build/evo-polkit-bridge.tmp $(pkg-config --cflags --libs polkit-agent-1)
        mv -f .build/evo-polkit-bridge.tmp .build/evo-polkit-bridge

        clang -O2 -Wall -Wextra -Werror bridges/tray_bridge.c \
            -o .build/evo-tray-bridge.tmp $(pkg-config --cflags --libs dbus-1)
        mv -f .build/evo-tray-bridge.tmp .build/evo-tray-bridge
    )
}

link_evoshell() {
    log "Linking dotfiles and evoshell..."
    if [[ ! -f "${EVOSHELL_ROOT}/workspace.blood" ]]; then
        echo "evoshell workspace not found at ${EVOSHELL_ROOT}/workspace.blood"
        exit 1
    fi
    bash "${EVOSHELL_ROOT}/scripts/link-dotfiles"
    bash "${EVOSHELL_ROOT}/scripts/install"
}

link_evoplayer() {
    log "Linking evoplayer into evoshell..."
    local evoplayer_root="${EVOPLAYER_ROOT:-${PROJECTS_DIR}/evoplayer}"
    clone_companion_repo evoplayer https://github.com/sebday/evoplayer.git "$evoplayer_root"
    bash "${evoplayer_root}/scripts/install"
}

link_evosync() {
    log "Installing EvoSync..."
    local evosync_root="${EVOSYNC_ROOT:-${PROJECTS_DIR}/evosync}"
    clone_companion_repo evosync https://github.com/sebday/evosync.git "$evosync_root"
    EVOSYNC_ROOT="$evosync_root" bash "${EVOSHELL_ROOT}/scripts/link-evosync"
}

link_evosnap() {
    log "Installing evosnap..."
    local evosnap_root="${EVOSNAP_ROOT:-${PROJECTS_DIR}/evosnap}"
    EVOSNAP_ROOT="$evosnap_root" bash "${EVOSHELL_ROOT}/scripts/link-evosnap"
}

link_evotorrent() {
    log "Installing evotorrent..."
    local evotorrent_root="${EVOTORRENT_ROOT:-${PROJECTS_DIR}/evotorrent}"
    EVOTORRENT_ROOT="$evotorrent_root" bash "${EVOSHELL_ROOT}/scripts/link-evotorrent"
}

# Limit journal size and trim old logs (audit: journald was ~4 GB before vacuum).
configure_journald() {
    log "Configuring journald..."
    sudo mkdir -p /etc/systemd/journald.conf.d
    if [[ ! -f /etc/systemd/journald.conf.d/size-limit.conf ]]; then
        sudo tee /etc/systemd/journald.conf.d/size-limit.conf > /dev/null <<'EOF'
[Journal]
SystemMaxUse=500M
EOF
        sudo systemctl restart systemd-journald
    fi
    log "Trimming journals older than 1 day..."
    sudo journalctl --vacuum-time=1d
}

# Enable UFW with a default-deny incoming policy (desktop: allow outbound only).
configure_ufw() {
    log "Configuring UFW firewall..."
    if ! command -v ufw >/dev/null 2>&1; then
        log "ufw not installed; skip"
        return 0
    fi

    sudo systemctl enable ufw

    if ! sudo ufw status 2>/dev/null | grep -q 'Status: active'; then
        sudo ufw default deny incoming
        sudo ufw default allow outgoing
        sudo ufw --force enable
    else
        log "UFW already active"
    fi

    sudo ufw status verbose | head -20 || true
}

# Google Ads Editor via Wine under /opt/google-ads-editor (no native Linux build).
configure_google_ads_editor() {
    log "Configuring Google Ads Editor (Wine)..."
    if ! command -v wine >/dev/null 2>&1; then
        log "wine not installed; skip"
        return 0
    fi

    local opt_root=/opt/google-ads-editor
    local prefix="${opt_root}/prefix"
    local msi_url=https://dl.google.com/adwords_editor/google_ads_editor.msi
    local msi_path="${opt_root}/install/google_ads_editor.msi"
    local launcher="${opt_root}/bin/google-ads-editor"
    local desktop="${HOME}/.local/share/applications/google-ads-editor.desktop"
    local user
    user=$(whoami)

    sudo mkdir -p "${opt_root}"/{prefix,install,bin}
    sudo chown -R "${user}:${user}" "${opt_root}"

    export WINEPREFIX="${prefix}"
    export WINEARCH=win64
    export WINEDEBUG=-all

    if [[ ! -d "${prefix}/drive_c" ]]; then
        log "Initializing Wine prefix..."
        wineboot --init
        winetricks -q win10
        winetricks -q vcrun2019 || winetricks -q vcrun2017 || true
    fi

    if ! find "${prefix}/drive_c" -iname 'google_ads_editor.exe' -print -quit 2>/dev/null | grep -q .; then
        log "Downloading Google Ads Editor MSI (~200 MB)..."
        curl -fL --retry 3 -o "${msi_path}" "${msi_url}"
        log "Installing Google Ads Editor..."
        wine msiexec /i "${msi_path}"
    else
        log "Google Ads Editor already installed in prefix"
    fi

    local exe_path
    exe_path=$(find "${prefix}/drive_c" -iname 'google_ads_editor.exe' 2>/dev/null | head -1)
    if [[ -z "${exe_path}" ]]; then
        log "WARNING: google_ads_editor.exe not found after install"
        return 0
    fi

    cat >"${launcher}" <<EOF
#!/usr/bin/env bash
export WINEPREFIX="${prefix}"
export WINEARCH=win64
export WINEDEBUG=-all
exec wine '${exe_path}' "\$@"
EOF
    chmod +x "${launcher}"

    local icon_path
    icon_path=$(find "${prefix}/drive_c/users/${user}/AppData/Local/Google/Google Ads Editor" \
        -path '*/assets/adslogo.png' 2>/dev/null | head -1)
    [[ -z "${icon_path}" ]] && icon_path=wine

    mkdir -p "${HOME}/.local/share/applications"
    cat >"${desktop}" <<EOF
[Desktop Entry]
Type=Application
Name=Google Ads Editor
Comment=Google Ads Editor (Wine)
Exec=${launcher}
Icon=${icon_path}
Categories=Office;
StartupNotify=true
EOF

    log "Google Ads Editor: ${launcher}"
}

# Grok Build is the official CLI (https://x.ai/cli/unified), not an Arch package.
# SHELL=/bin/sh keeps that installer from appending a PATH block to ~/.bashrc,
# which is a symlink into this repo. ~/.profile already puts ~/.local/bin on PATH,
# and the installer symlinks grok there when that directory is on PATH.
install_grok() {
    local bin_dir="${HOME}/.grok/bin"
    local local_bin="${HOME}/.local/bin"
    local host="${bin_dir}/agent-host"
    mkdir -p "$local_bin"
    if [[ -x "$host" || -x "${bin_dir}/grok" || -x "${local_bin}/grok" ]]; then
        log "Grok Build already installed"
        if [[ -x "$host" ]]; then
            ln -sfn "$host" "${local_bin}/grok"
            ln -sfn "$host" "${local_bin}/agent"
            ln -sfn "$host" "${local_bin}/cursor-agent"
        elif [[ -x "${bin_dir}/grok" && ! -e "${local_bin}/grok" ]]; then
            ln -sf "${bin_dir}/grok" "${local_bin}/grok"
        fi
        if [[ -e "${bin_dir}/agent" && ! -e "${local_bin}/agent" ]]; then
            ln -sf "${bin_dir}/agent" "${local_bin}/agent"
        fi
        return 0
    fi
    log "Installing Grok Build..."
    PATH="${local_bin}:${PATH}" SHELL=/bin/sh bash -c 'set -o pipefail; curl -fsSL https://x.ai/cli/unified/install.sh | bash'
}

# Install and configure mise for managing dev tools.
install_mise_tools() {
    log "Installing mise tools from global config..."

    if ! command -v mise &> /dev/null; then
        log "ERROR: mise installation failed. Skipping dev tool setup."
        return 0
    fi

    local mise_src="${EVOSHELL_ROOT}/.config/mise"
    local mise_dst="${HOME}/.config/mise"
    if [[ -d "$mise_src" && ! -e "$mise_dst" ]]; then
        mkdir -p "${HOME}/.config"
        ln -sfn "$mise_src" "$mise_dst"
    fi

    if [[ ! -f "${HOME}/.config/mise/config.toml" ]]; then
        log "ERROR: mise config missing at ${HOME}/.config/mise/config.toml. Skipping dev tool setup."
        return 0
    fi

    mise install
}

main() {
    log "Starting Hyprland setup on Arch Linux"

    install_dependencies
    clone_dotfiles
    install_pacman_packages
    install_yay
    install_aur_packages
    install_hypr_bin
    install_blood_toolchain
    install_wgpu_native
    install_blood_cc
    build_evoshell
    link_evoshell
    link_evoplayer
    link_evosync
    link_evosnap
    link_evotorrent
    configure_greetd
    install_mise_tools
    install_grok
    configure_evotheme_server
    configure_networking
    configure_timesync
    configure_realtime
    configure_network_group
    configure_journald
    configure_ufw
    configure_google_ads_editor

    if [[ -x "${HOME}/.local/bin/evotheme" ]]; then
        log "Applying default font..."
        "${HOME}/.local/bin/evotheme" font apply
    elif [[ -x "${EVOSHELL_ROOT}/.build/evotheme" ]]; then
        log "Applying default font..."
        "${EVOSHELL_ROOT}/.build/evotheme" font apply
    fi

    log "Setup complete! Please reboot your system."
}

main 