#!/bin/sh
# atmoz/sftp runs every script in /etc/sftp.d before sshd starts. The served
# directory arrives as a Docker volume owned by root, and atmoz only chowns
# directories it created itself — so it is handed to the demo user here.
set -e
chown demo:users /home/demo/upload
chmod 0755 /home/demo/upload
