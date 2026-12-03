#!/bin/sh

BASE_DIR=$(pwd)/cellphone
cd $BASE_DIR

# Pinned upstream commits: the patches below apply to exactly these.
TSLIB_COMMIT=32f33e5d000e99c1b83c27855aa509fe76edb23a
LV_PORT_COMMIT=367fb3140f33a3a7ab622ac33cc38ddd408fd913    # branch cellphone

build_tslib() {
    if [ -f build/lib/libts.so.0 ]; then
        echo "tslib was built"
        return
    fi
    TMP=$PATH
    export PATH=$BASE_DIR/../buildroot-2026.02/output/host/bin:$PATH
    if [ -d tslib ]; then rm -rf tslib; fi
    git clone https://github.com/libts/tslib.git
    cd tslib
    git checkout $TSLIB_COMMIT

    ./autogen.sh
    ./configure \
      --host=arm-linux \
      --prefix=/usr \
      --sysconfdir=/etc \
      --enable-static \
      --disable-debug \
      --enable-input=static \
      --enable-linear=static \
      --enable-pthres=static \
      --enable-dejitter=static \
      CFLAGS="-Os -fPIC"
    make -j`nproc`
    cd ..
    mkdir -p build/lib/ts
    mkdir -p build/bin
    mkdir -p build/include
    cp -a tslib/plugins/.libs/*.so build/lib/ts
    cp -a tslib/plugins/.libs/*.a build/lib/ts
    cp -a tslib/src/.libs/libts.so.* build/lib
    cp -a tslib/src/.libs/libts.a build/lib
    cp -a tslib/tests/.libs/* build/bin
    cp tslib/src/tslib.h build/include
    cd $BASE_DIR
    export PATH=$TMP
}

# The patches are `git format-patch` mails: *-lvgl.patch become commits in
# lv_port_linux/lvgl, the others commits in lv_port_linux, both on the branch
# cellphone-patches. The why of each change is in its commit message.
BRANCH=cellphone-patches
PORT_DIR=$BASE_DIR/lv_port_linux

patch_list() {      # $1 = lvgl|port
    if [ "$1" = lvgl ]; then
        ls "$BASE_DIR"/0*-lvgl.patch
    else
        ls "$BASE_DIR"/0*.patch | grep -v -e '-lvgl\.patch$'
    fi
}

tree_dir() {
    if [ "$1" = lvgl ]; then echo "$PORT_DIR/lvgl"; else echo "$PORT_DIR"; fi
}

# Fixed committer and date, so every build produces the same commit hashes.
apply_patches() {   # $1 = lvgl|port
    git -C "$(tree_dir $1)" checkout -q -B $BRANCH &&
    GIT_COMMITTER_NAME=cellphone-build GIT_COMMITTER_EMAIL=build@localhost \
        git -C "$(tree_dir $1)" -c commit.gpgsign=false -c apply.whitespace=nowarn \
        am -q --committer-date-is-author-date $(patch_list $1)
}

# Write the commits of $1 since the pinned upstream commit to directory $2.
# The n-th commit keeps the name of the n-th existing patch; a new commit gets
# the next free number.
export_patches() {
    dir=$(tree_dir $1)
    if [ "$1" = lvgl ]; then
        base=$(git -C "$PORT_DIR" rev-parse "$LV_PORT_COMMIT:lvgl") || return 1
    else
        base=$LV_PORT_COMMIT
    fi
    if ! git -C "$dir" merge-base --is-ancestor $base HEAD; then
        echo "$1: HEAD is not based on the pinned commit $base" >&2
        return 1
    fi
    n=0
    last=$(ls "$BASE_DIR"/0*.patch "$2"/0*.patch 2>/dev/null | sed 's,.*/0*,,; s,-.*,,' | sort -n | tail -1)
    for c in $(git -C "$dir" rev-list --reverse $base..HEAD); do
        n=$((n + 1))
        name=$(patch_list $1 | sed -n "${n}p")
        if [ -n "$name" ]; then
            name=$(basename "$name")
        else
            last=$((last + 1))
            name=$(printf '%04d-%s-%s.patch' $last "$(git -C "$dir" show -s --format=%f $c)" $1)
        fi
        git -C "$dir" -c diff.noprefix=false -c diff.mnemonicPrefix=false -c format.signOff=false \
            format-patch -1 -N --stdout --zero-commit --full-index --no-signature \
            --no-renames --no-ext-diff --no-color $c > "$2/$name" || return 1
    done
    if [ $n -lt $(patch_list $1 | wc -l) ]; then
        echo "$1: fewer commits ($n) than patches; delete the dropped patch first" >&2
        return 1
    fi
}

# Local edits that no patch holds yet. lv_port_linux/cross_compile.cmake is
# deleted on purpose, and the lvgl submodule is checked on its own.
check_tree() {
    for k in lvgl port; do
        d=$(tree_dir $k)
        if [ ! -e "$d/.git" ]; then
            echo "$k: $d is not a git tree" >&2
            return 1
        fi
        if [ -n "$(git -C "$d" status --porcelain --ignore-submodules=all -- . ':!cross_compile.cmake')" ]; then
            echo "$k: uncommitted changes in $d" >&2
            return 1
        fi
        if [ -n "$(git -C "$d" stash list)" ] ||
           [ -n "$(git -C "$d" rev-list -1 --branches --not HEAD --remotes)" ]; then
            echo "$k: a stash or another branch in $d has commits of its own" >&2
            return 1
        fi
    done
    tmp=$(mktemp -d) || return 1
    ok=0
    for k in lvgl port; do
        export_patches $k "$tmp" || ok=1
    done
    for f in "$tmp"/*.patch; do
        cmp -s "$f" "$BASE_DIR/$(basename "$f")" || { echo "not exported: $(basename "$f")" >&2; ok=1; }
    done
    rm -rf "$tmp"
    return $ok
}

# Full, reproducible build: the source of truth is "fresh clone + patches".
# Wipes lv_port_linux/ and reconstructs it. Stops first if that tree holds
# anything the patches don't; FORCE=1 discards it.
build_cellphone() {
    if [ -d lv_port_linux ]; then
        if [ "$FORCE" != 1 ] && ! check_tree; then
            echo "cellphone: lv_port_linux/ has changes that a full build would delete." >&2
            echo "Commit them there and run 'make cellphone-patches', or use FORCE=1 to discard them." >&2
            exit 1
        fi
        rm -rf lv_port_linux
    fi
    echo "cellphone: full build (clone + patches)"
    git clone https://github.com/rota1001/lv_port_linux.git || exit 1
    cd lv_port_linux
    git checkout $LV_PORT_COMMIT || exit 1
    git submodule update --init --recursive || exit 1
    apply_patches port || exit 1
    apply_patches lvgl || exit 1
    rm -f cross_compile.cmake
    cmake -B build -DCMAKE_TOOLCHAIN_FILE="$BASE_DIR/cross_compile.cmake"
    cmake --build build -j$(nproc)
    cd $BASE_DIR
    cp lv_port_linux/build/bin/lvglsim build/bin
}

# Incremental build from the CURRENT lv_port_linux/ working tree exactly as it
# is right now -- no clone, no patches. Whatever the code currently says is what
# gets built. Requires a prior full build (so the tree + cmake cache exist).
rebuild_cellphone() {
    if [ ! -d lv_port_linux ]; then
        echo "rebuild: lv_port_linux/ not found -- run a full build first" >&2
        return 1
    fi
    echo "cellphone: rebuild from current working tree (patches ignored)"
    cd lv_port_linux
    # Always reconfigure: sources are globbed, so new files are missed otherwise.
    cmake -B build -DCMAKE_TOOLCHAIN_FILE="$BASE_DIR/cross_compile.cmake"
    cmake --build build -j$(nproc)
    cd $BASE_DIR
    mkdir -p build/bin
    cp lv_port_linux/build/bin/lvglsim build/bin
}

case "$1" in
    patches) export_patches lvgl "$BASE_DIR" && export_patches port "$BASE_DIR" ;;
    check)   check_tree && echo "cellphone: every change is in a patch" ;;
    rebuild) build_tslib; rebuild_cellphone ;;
    *)       build_tslib; build_cellphone ;;
esac
