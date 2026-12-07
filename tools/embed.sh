#!/bin/sh
# embed.sh <input> <output.h>
# Turns a file into a C byte array so the payload can serve the UI page
# without needing any files on the console. Uses only od + sed (POSIX).
set -eu
in="$1"
out="$2"
{
  echo "/* Generated from $in by tools/embed.sh - do not edit. */"
  echo "#pragma once"
  echo "static const unsigned char ui_index_html[] = {"
  od -An -v -tx1 "$in" | sed 's/\([0-9a-f][0-9a-f]\)/0x\1,/g'
  echo "0x00};"
  echo "static const unsigned long ui_index_html_len = sizeof(ui_index_html) - 1;"
} > "$out.tmp"
mv "$out.tmp" "$out"
