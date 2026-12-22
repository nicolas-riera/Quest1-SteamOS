#!/bin/sh
# clean_up.sh FOLDER: the end of full-image.yml's jobs, also after a failure or a cancel. Meta's and Valve's files and the
# installed system never outlive the run
set -e
Q1=$1
case $Q1 in /var/tmp/q1*) ;; *) echo "not a work folder of full-image.yml: $Q1"; exit 2 ;; esac
sudo machinectl terminate q1img 2>/dev/null || true
findmnt -rn -o TARGET | { grep "^$Q1" || true; } | sort -r | while read -r m; do sudo umount -l "$m" || true; done
losetup -ln -O NAME,BACK-FILE | { grep " $Q1" || true; } | while read -r l _; do sudo losetup -d "$l" || true; done
sudo rm -rf "$Q1"
if [ -e "$Q1" ]; then echo "::error::$Q1 is still there"; exit 1; fi
echo "nothing left in $Q1"; df -h /
