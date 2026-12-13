#!/bin/sh
# Build QNX POSIX PubSub (QPP), Apache-2.0, at a pinned commit, without changes.
# It is used only as an independent service to test against; it is not redistributed.
set -eu
cd "$(dirname "$0")/.."
commit=b5ca892f37464bea4ff88db3fdbbb2cc651da6a8
dir=build/qpp
if [ ! -d "$dir/.git" ]; then
    git init -q "$dir"
    git -C "$dir" remote add origin https://github.com/qnx/qnx-posix-publish-subscribe.git
fi
git -C "$dir" fetch -q --depth 1 origin "$commit"
git -C "$dir" checkout -q --detach "$commit"
{ make -C "$dir/lib/libqpp" CPULIST=x86_64 && make -C "$dir/qpp" CPULIST=x86_64; } > build/qpp.log 2>&1 ||
    { tail -5 build/qpp.log >&2; exit 2; }
echo "Built $dir/qpp/nto/x86_64/o/qpp at $commit"
