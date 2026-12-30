#!/bin/sh
# Fetch the pinned DuckDB-WASM, uPlot and Leaflet into www/stats/vendor/ (run once, needs Node).
# duckdb-browser.mjs imports "apache-arrow", so it's bundled with esbuild into one file.
set -eu
DUCKDB=1.32.0
UPLOT=1.6.32
LEAFLET=1.9.4
ESBUILD=0.25.0

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/www/stats/vendor"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

cd "$TMP"
npm init -y >/dev/null
npm install --silent --no-audit --no-fund "@duckdb/duckdb-wasm@$DUCKDB" "uplot@$UPLOT" "leaflet@$LEAFLET" "esbuild@$ESBUILD"

D="$OUT/duckdb-$DUCKDB"
U="$OUT/uplot-$UPLOT"
L="$OUT/leaflet-$LEAFLET"
rm -rf "$OUT"
mkdir -p "$D" "$U" "$L"
echo 'export * from "@duckdb/duckdb-wasm";' > entry.mjs
npx esbuild entry.mjs --bundle --format=esm --minify --log-level=warning --outfile="$D/duckdb.mjs"
cp node_modules/@duckdb/duckdb-wasm/dist/duckdb-eh.wasm "$D/"
cp node_modules/@duckdb/duckdb-wasm/dist/duckdb-browser-eh.worker.js "$D/"
cp node_modules/uplot/dist/uPlot.esm.js node_modules/uplot/dist/uPlot.min.css "$U/"
# Without its images: the app draws its own markers
npx esbuild node_modules/leaflet/dist/leaflet-src.esm.js --format=esm --minify --log-level=warning --outfile="$L/leaflet.js"
cp node_modules/leaflet/dist/leaflet.css "$L/"
echo "vendored into $OUT:"
ls -la "$D" "$U" "$L"
