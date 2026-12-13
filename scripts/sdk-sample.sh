#!/bin/sh
# Compile the unmodified name_attach sample in the locally installed QNX 8 manual.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/x86_64
python3 - "$QNX_TARGET" <<'PY'
from pathlib import Path
import sys, re, html
doc = Path(sys.argv[1]) / 'usr/help/eclipse/plugins/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html'
text = html.unescape(re.sub('<[^>]*>', '', doc.read_text()))
sample = text.split('Examples:',1)[1].split('Classification:',1)[0].strip()
if 'int main(' not in sample or 'name_attach(NULL' not in sample or not sample.endswith('}'):
    raise SystemExit("Unsupported manual format")
Path('build/name-attach.c').write_text(sample + '\n')
PY
qcc -V"${VARIANT:-gcc_ntox86_64}" -O2 -std=c11 -D_QNX_SOURCE build/name-attach.c -o build/x86_64/sdk-sample
