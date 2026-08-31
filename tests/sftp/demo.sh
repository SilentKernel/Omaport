#!/usr/bin/env sh
# Proof 7: Omaport against a real SFTP server.
#
# Brings up a throwaway atmoz/sftp container on 127.0.0.1:2222, builds the
# demo driver (Omaport's own models, not the rclone CLI), runs
# connect → browse → upload → download → edit → verify against it, and tears
# the container down again — including its volume — whether it passed or not.
#
# Nothing here is part of ./bin/test: that suite must run on a machine with no
# Docker. Nothing here is committed either: the keypair and the served data are
# generated per run and gitignored.
set -eu

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
ROOT="$(CDPATH= cd -- "$HERE/../.." && pwd)"
KEYS="$HERE/.keys"
BUILD="$ROOT/build/sftp_demo"
PORT=2222

if ! command -v docker >/dev/null 2>&1; then
  echo "docker is required for this demo. The test suite does not need it." >&2
  exit 1
fi
if ! docker info >/dev/null 2>&1; then
  echo "the docker daemon is not running." >&2
  exit 1
fi

compose() {
  if docker compose version >/dev/null 2>&1; then
    docker compose "$@"
  else
    docker-compose "$@"
  fi
}

cleanup() {
  status=$?
  echo
  echo "── Tearing the server down"
  (cd "$HERE" && compose down -v >/dev/null 2>&1) || true
  rm -rf "$KEYS"
  exit "$status"
}
trap cleanup EXIT INT TERM

echo "── A throwaway keypair"
rm -rf "$KEYS"
mkdir -p "$KEYS"
ssh-keygen -q -t ed25519 -N '' -C 'omaport-demo' -f "$KEYS/demo" </dev/null
chmod 600 "$KEYS/demo"
# The container reads the public key as an authorized key for `demo`.
echo "   $KEYS/demo (never committed)"

echo
echo "── Starting the SFTP server on 127.0.0.1:$PORT"
(cd "$HERE" && compose up -d)

printf '   waiting for the port'
attempt=0
until (exec 3<>/dev/tcp/127.0.0.1/$PORT) 2>/dev/null; do
  attempt=$((attempt + 1))
  if [ "$attempt" -gt 60 ]; then
    echo
    echo "the server never accepted a connection on $PORT." >&2
    (cd "$HERE" && compose logs) >&2
    exit 1
  fi
  printf '.'
  sleep 1
done
exec 3<&- 2>/dev/null || true
echo " up"

# sshd needs a moment after the port opens before it will accept an auth.
sleep 2

echo
echo "── Building the demo driver"
mkdir -p "$BUILD"
(cd "$BUILD" && qmake6 "$HERE/sftp_demo.pro" >/dev/null && make -j"$(nproc)" >/dev/null)

# A scripted editor, exactly as fileeditor_tests.cpp uses: a real process that
# saves a real file, so the edit round trip is not simulated anywhere.
cat > "$KEYS/editor.sh" <<'EDITOR'
#!/bin/sh
set -e
printf 'edited on the remote\n' >> "$1"
EDITOR
chmod +x "$KEYS/editor.sh"

echo
echo "── Driving Omaport"
EDITOR="$KEYS/editor.sh" VISUAL="$KEYS/editor.sh" \
  "$BUILD/sftp_demo" 127.0.0.1 "$PORT" demo "$KEYS/demo"

echo
echo "── What the server itself holds now"
# Read back through a second, independent path: if this disagrees with what
# Omaport reported, Omaport was reporting its own cache.
docker exec "$(cd "$HERE" && compose ps -q sftp)" \
  sh -c 'ls -l /home/demo/upload && cat /home/demo/upload/omaport-demo.txt'
