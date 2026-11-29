#!/usr/bin/env bash
# Build a portable Linux x86_64 NSUM CLI release archive.
#
# Usage: tools/package_linux.sh <build-dir> <output.tar.gz> [docs-dir]
# The build dir must contain deploy/NeoServerUpdateModpack built with
# -DNSUM_LINUX_CLI=ON. Qt runtime libraries and the Qt TLS plugins are
# bundled so the archive runs on a machine without Qt installed.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${1:?build dir required}"
OUT="${2:?output tar.gz required}"
DOCS="${3:-}"
DEPLOY="$BUILD/deploy"
EXE="$DEPLOY/NeoServerUpdateModpack"

if [[ ! -x "$EXE" ]]; then
    echo "missing $EXE (configure with -DNSUM_LINUX_CLI=ON and build)" >&2
    exit 1
fi

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
cp -a "$DEPLOY/." "$STAGE/"
mkdir -p "$STAGE/lib" "$STAGE/plugins/tls" "$STAGE/plugins/networkinformation"
rm -f "$STAGE"/*.log

if [[ -n "$DOCS" && -d "$DOCS" ]]; then
    mkdir -p "$STAGE/docs"
    cp -a "$DOCS/." "$STAGE/docs/"
fi

QT_PLUGIN_DIR="/usr/lib/x86_64-linux-gnu/qt6/plugins"
if [[ -d "$QT_PLUGIN_DIR/tls" ]]; then
    cp -aL "$QT_PLUGIN_DIR/tls/." "$STAGE/plugins/tls/" 2>/dev/null || true
fi
if [[ -d "$QT_PLUGIN_DIR/networkinformation" ]]; then
    cp -aL "$QT_PLUGIN_DIR/networkinformation/." "$STAGE/plugins/networkinformation/" 2>/dev/null || true
fi
rmdir "$STAGE/plugins/networkinformation" 2>/dev/null || true

cat > "$STAGE/qt.conf" <<'EOF'
[Paths]
Prefix=.
Plugins=plugins
EOF

# Collect the non-glibc dependency closure of the executable and plugins.
declare -A COPIED=()
SKIP_RE='^(linux-vdso|/lib64/ld-linux|/lib/x86_64-linux-gnu/(libc|libm|libpthread|libdl|librt|libresolv)\.so)'
process() {
    local file="$1"
    [[ -f "$file" ]] || return 0
    while IFS= read -r line; do
        local path
        path="$(awk '{ for (i = 1; i <= NF; i++) if ($i == "=>") { print $(i+1); exit } }' <<<"$line")"
        [[ -n "$path" && "$path" == /* ]] || continue
        [[ "$path" =~ $SKIP_RE ]] && continue
        local base
        base="$(basename "$path")"
        [[ -n "${COPIED[$base]:-}" ]] && continue
        COPIED[$base]=1
        cp -L "$path" "$STAGE/lib/$base"
        process "$path"
    done < <(ldd "$file" 2>/dev/null || true)
}

process "$EXE"
while IFS= read -r -d '' plugin; do
    process "$plugin"
done < <(find "$STAGE/parsers" "$STAGE/pointers" "$STAGE/exporters" "$STAGE/plugins" -type f -name '*.so' -print0)

# Qt's OpenSSL TLS backend dlopen()s libssl/libcrypto, so ldd does not list
# them. Bundle them explicitly or Qt silently falls back to "cert-only".
for pattern in 'libssl.so.*' 'libcrypto.so.*'; do
    for path in /usr/lib/x86_64-linux-gnu/$pattern; do
        [[ -f "$path" && ! -L "$path" ]] || continue
        cp -L "$path" "$STAGE/lib/$(basename "$path")"
    done
done
if [[ -d /usr/lib/x86_64-linux-gnu/ossl-modules ]]; then
    mkdir -p "$STAGE/lib/ossl-modules"
    cp -aL /usr/lib/x86_64-linux-gnu/ossl-modules/. "$STAGE/lib/ossl-modules/" 2>/dev/null || true
fi

if [[ ! -f "$STAGE/plugins/tls/libqopensslbackend.so" || ! -f "$STAGE/lib/libssl.so.3" ]]; then
    echo "missing Qt OpenSSL TLS backend or libssl.so.3; package would only support cert-only" >&2
    exit 1
fi

cat > "$STAGE/nsum" <<'EOF'
#!/bin/sh
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export LD_LIBRARY_PATH="$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$DIR/plugins"
[ -d "$DIR/lib/ossl-modules" ] && export OPENSSL_MODULES="$DIR/lib/ossl-modules"
exec "$DIR/NeoServerUpdateModpack" "$@"
EOF
chmod +x "$STAGE/nsum" "$STAGE/NeoServerUpdateModpack"

cat > "$STAGE/README-LINUX.txt" <<'EOF'
NSUM Runtime for Linux (x86_64, CLI)

Run:
  ./nsum info version
  ./nsum exec build --repo <repo> --modpack <branch> --format nsum --export out.nsumpack

The archive bundles the Qt runtime required by the CLI. Git is required and is
taken from PATH (install git with your distribution package manager).
Docs are under docs/. See docs/zh/user/cli.md (or docs/en/user/cli.md).
EOF

if [[ -f "$ROOT/LICENSE" ]]; then
    cp "$ROOT/LICENSE" "$STAGE/LICENSE"
fi

mkdir -p "$(dirname "$OUT")"
TOP="$(basename "$OUT" .tar.gz)"
tar -C "$STAGE" --transform "s,^\\./,${TOP}/," -czf "$OUT" .
echo "created $OUT"
