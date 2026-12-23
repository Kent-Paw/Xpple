#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds the iPhone Duo pose helper (guest/duo-pose, arm64e, iOS SDK) into
# build/guest-duo-pose/duo-pose, ad hoc signed with its entitlements. The app puts it into
# the root's /usr/local/bin at every boot (GuestFiles) and fwprep registers its job.
set -eu
cd "$(dirname "$0")/.."
O=build/guest-duo-pose
mkdir -p "$O"
T="$O/duo-pose.new"
rm -f "$T"
trap 'rm -f "$T"' EXIT
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -g -Wall \
  -framework Foundation guest/duo-pose/duo-pose.c -o "$T"
codesign -f -s - --entitlements guest/duo-pose/duo-pose.entitlements "$T"
mv "$T" "$O/duo-pose"
ls -l "$O/duo-pose"
