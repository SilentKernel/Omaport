#!/usr/bin/env sh
# Phase 08's proof: an agent-authenticated SFTP bookmark, opened by a process
# started the way the Omarchy launcher starts one — with no SSH_AUTH_SOCK.
#
# Brings up the same throwaway atmoz/sftp container demo.sh uses, starts a
# plain ssh-agent in a temporary XDG_RUNTIME_DIR, loads the server's key into
# it, and runs the driver with SSH_AUTH_SOCK deliberately unset. Discovery has
# to find the socket, or the listing fails exactly as the bug did.
#
# Then it does it again with the agent killed, to show what the user is told
# when there is no agent at all.
#
# Nothing here is part of ./bin/test: that suite must run on a machine with no
# Docker. The keypair and the runtime dir are per run and never committed.
set -eu

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
ROOT="$(CDPATH= cd -- "$HERE/../.." && pwd)"
KEYS="$HERE/.keys"
BUILD="$ROOT/build/agent_demo"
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

RUNTIME="$(mktemp -d)"

cleanup() {
  status=$?
  echo
  echo "── Tearing it all down"
  [ -n "${SSH_AGENT_PID:-}" ] && kill "$SSH_AGENT_PID" 2>/dev/null || true
  (cd "$HERE" && compose down -v >/dev/null 2>&1) || true
  rm -rf "$KEYS" "$RUNTIME"
  exit "$status"
}
trap cleanup EXIT INT TERM

echo "── A throwaway keypair"
rm -rf "$KEYS"
mkdir -p "$KEYS"
ssh-keygen -q -t ed25519 -N '' -C 'omaport-agent-demo' -f "$KEYS/demo" </dev/null
chmod 600 "$KEYS/demo"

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
sleep 2

# The agent lives where a systemd user unit would put it, inside a runtime dir
# of our own: the driver finds it by looking, never by being told.
AGENT_SOCK="$RUNTIME/ssh-agent.socket"
echo
echo "── An ssh-agent at $AGENT_SOCK"
eval "$(ssh-agent -a "$AGENT_SOCK" -s)" >/dev/null
SSH_AUTH_SOCK="$AGENT_SOCK" ssh-add "$KEYS/demo" 2>&1 | sed 's/^/   /'
SSH_AUTH_SOCK="$AGENT_SOCK" ssh-add -l | sed 's/^/   /'

# Something to see: a listing that comes back empty proves authentication just
# as well, but far less obviously.
docker exec "$(cd "$HERE" && compose ps -q sftp)" \
  sh -c 'echo hello > /home/demo/upload/served-by-the-container.txt'

echo
echo "── Building the driver"
mkdir -p "$BUILD"
(cd "$BUILD" && qmake6 "$HERE/agent_demo.pro" >/dev/null && make -j"$(nproc)" >/dev/null)

echo
echo "── Driving Omaport with SSH_AUTH_SOCK unset"
env -u SSH_AUTH_SOCK XDG_RUNTIME_DIR="$RUNTIME" HOME="$RUNTIME" \
  "$BUILD/agent_demo" 127.0.0.1 "$PORT" demo

echo
echo "── And again with the agent stopped"
kill "$SSH_AGENT_PID" 2>/dev/null || true
SSH_AGENT_PID=""
rm -f "$AGENT_SOCK"
env -u SSH_AUTH_SOCK XDG_RUNTIME_DIR="$RUNTIME" HOME="$RUNTIME" \
  "$BUILD/agent_demo" 127.0.0.1 "$PORT" demo --expect-no-agent

echo
echo "── Both halves proven"
