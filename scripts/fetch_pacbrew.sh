#!/usr/bin/env bash
# Baixa libs PacBrew (mesmas do Switchfin/GMCA) para linkar libmpv no Kick.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="${PACBREW_ROOT:-$ROOT/third_party/pacbrew}"
BASE_URL="${PACBREW_URL:-https://github.com/dragonflylee/switchfin/releases/download/pacbrew}"
PKGS=(
  musl-1.5-3
  mbedtls-2.28.10-2
  sdl2-2.0.18-19
  libcurl-8.4.0-1
  dav1d-1.5.5-1
  ffmpeg-7.1.6-4
  libmpv-0.36.0-3
)
mkdir -p "$DEST"
cd "$DEST"
for p in "${PKGS[@]}"; do
  f="ps4-openorbis-${p}-any.pkg.tar.gz"
  if [ ! -f "$f" ]; then
    echo "baixando $f"
    if ! curl -fsSL -o "$f" "$BASE_URL/$f"; then
      echo "AVISO: falhou baixar $f (seguindo)"
      rm -f "$f"
      continue
    fi
  fi
  echo "extraindo $f"
  tar -xzf "$f" || echo "AVISO: falhou extrair $f"
done
# Pacote fixo que sumiu da release (ja aconteceu com o ffmpeg-7.1.5-4: virou 7.1.6-4 e o link do libmpv quebrou, porque o ffmpeg antigo do
# container GMCA entrou no lugar): procura na lista de arquivos da release o mais novo com a MESMA versao maior.menor (ex.: ffmpeg 7.1.x).
list_assets() {
  if [ ! -s extra_list.txt ]; then
    { gh api repos/dragonflylee/switchfin/releases/tags/pacbrew --paginate --jq '.assets[].name' 2>/dev/null \
      || curl -fsSL https://api.github.com/repos/dragonflylee/switchfin/releases/tags/pacbrew 2>/dev/null \
         | python3 -c 'import sys,json; [print(a["name"]) for a in json.load(sys.stdin).get("assets",[])]' 2>/dev/null; } \
      | grep -E '^ps4-openorbis-.*-any\.pkg\.tar\.gz$' | sort -V > extra_list.txt || true
  fi
}
for p in "${PKGS[@]}"; do
  f="ps4-openorbis-${p}-any.pkg.tar.gz"
  [ -f "$f" ] && continue
  list_assets
  base=$(echo "$p" | sed -E 's/-[0-9][^-]*-[0-9]+$//')
  ver=$(echo "$p" | sed -E 's/^.*-([0-9][^-]*)-[0-9]+$/\1/')
  mm=$(echo "$ver" | cut -d. -f1-2 | sed 's/\./\\./g')
  cand=$(grep -E "^ps4-openorbis-${base}-${mm}[.0-9]*-[0-9]+-any\.pkg\.tar\.gz$" extra_list.txt 2>/dev/null | sort -V | tail -1 || true)
  if [ -n "$cand" ] && curl -fsSL -o "$cand" "$BASE_URL/$cand"; then
    echo "AVISO: $f nao existe mais; usando $cand"
    tar -xzf "$cand" || echo "AVISO: falhou extrair $cand"
  else
    echo "ERRO: $p nao encontrado na release e sem substituto (${base} ${ver})"
  fi
done
# Dependencias extras (libass, freetype, fribidi, harfbuzz, libpng, zlib, bzip2, libsamplerate...): o libmpv.a e estatico e precisa delas.
# Em vez de adivinhar nomes/versoes, le a lista de pacotes da release e baixa os que ainda nao vieram (a versao mais nova de cada).
if command -v gh >/dev/null 2>&1; then
  have=" ${PKGS[*]} "
  gh api repos/dragonflylee/switchfin/releases/tags/pacbrew --paginate --jq '.assets[].name' 2>/dev/null \
    | grep -E '^ps4-openorbis-.*-any\.pkg\.tar\.gz$' | sort -V > extra_list.txt || true
  echo "pacotes ps4-openorbis na release: $(wc -l < extra_list.txt)"
  cp extra_list.txt "$ROOT/pacbrew-assets.txt" 2>/dev/null || true
  declare -A newest
  while read -r f; do
    base=$(echo "$f" | sed -E 's/^ps4-openorbis-(.*)-[0-9][^-]*-[0-9]+-any\.pkg\.tar\.gz$/\1/')
    newest[$base]="$f"
  done < extra_list.txt
  for base in "${!newest[@]}"; do
    f="${newest[$base]}"
    # pula o que ja foi baixado pela lista fixa (mesmo nome base)
    skip=0
    for p in "${PKGS[@]}"; do
      pb=$(echo "$p" | sed -E 's/-[0-9][^-]*-[0-9]+$//')
      [ "$pb" = "$base" ] && skip=1
    done
    [ "$skip" = 1 ] && continue
    if [ ! -f "$f" ]; then
      echo "baixando extra $f"
      curl -fsSL -o "$f" "$BASE_URL/$f" || { echo "falhou $f (ignorado)"; continue; }
    fi
    tar -xzf "$f" || true
  done
fi
# Layout: opt/pacbrew/ps4/openorbis/usr/{lib,include}
if [ -d opt/pacbrew/ps4/openorbis ]; then
  echo "PACBREW_PREFIX=$DEST/opt/pacbrew/ps4/openorbis"
  echo "$DEST/opt/pacbrew/ps4/openorbis" > "$DEST/PREFIX"
fi
if [ -f opt/pacbrew/ps4/openorbis/usr/lib/libmpv.a ]; then ls -la opt/pacbrew/ps4/openorbis/usr/lib/libmpv.a; else echo "AVISO: libmpv.a nao encontrado"; fi
