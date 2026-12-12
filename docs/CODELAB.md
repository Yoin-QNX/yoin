# Catch a dashboard reading the wrong door

You need Python 3.10+, Make, curl, sha256sum and a C11 compiler on a Linux host. Run the commands in the same shell from the root of the checkout. The first download needs internet access.

## 1. Find a mistake a type check misses

```sh
make demo
```

Open `build/report.html`. The steering wheel marks the driver. The highlighted door shows which signal the reader selected. Switch between **QNX QPP** left-hand and right-hand drive. The temperature warning stays. The door warning appears only on the right.

Compare these two files.

```sh
cat readers/original.csv
cat readers/dashboard.json
```

The CSV says what the code will read. The JSON says what the dashboard should mean. The original CSV always uses `Left`. The requirement uses `{driver}`, which expands to `Right` when you specify `--driver right`. Both door signals are booleans. The independent requirement is what catches the mistake.

## 2. Check the corrected reader

```sh
for side in left right
do
    ./signalfit.py readers/qpp.csv catalogs/qpp.json --driver "$side" --intent readers/dashboard.json
done
```

Both checks should pass. The corrected CSV also uses an eight-byte `double` for the left temperature setting. In the VSS 3.0 reference, the same path holds a one-byte `int8`. Select **VSS 3.0** with **QPP fix** active to see why the two versions need different readers.

## 3. Add average speed with a unit mistake

Keep the shipped inputs intact. Add an average speed field in a working copy and give it the unit miles per hour. The pinned catalog declares kilometres per hour.

```sh
cp readers/qpp.csv build/extended.csv
echo 'average_speed,Vehicle/AverageSpeed,float,mph' >> build/extended.csv
python3 - <<'PY'
import json
from pathlib import Path
requirements = json.loads(Path('readers/dashboard.json').read_text())
requirements['average_speed'] = 'Vehicle/AverageSpeed'
Path('build/extended.json').write_text(json.dumps(requirements, indent=2))
PY
./signalfit.py build/extended.csv catalogs/qpp.json --driver right --intent build/extended.json
```

The command exits with status 1. Look for `UNIT` on line 6. A valid path and a valid float still leave the dashboard with the wrong scale.

## 4. Generate the C inputs

Use the catalog’s unit in the reader. If the display needs miles per hour, conversion belongs after the read. Changing the declaration alone never converts a value.

```sh
sed -i 's/,mph$/,km\/h/' build/extended.csv
make host READER=build/extended.csv INTENT=build/extended.json DRIVER=right
cat build/bindings.h
make test
```

Look for `average_speed` and `Row1/Right/IsOpen` in the header. The C reader requests each declared datatype through QPP’s `?datatype=` modifier when it opens a value. The host tests use ordinary files to exercise those path names, binary widths and metadata handling.

Try omitting `--driver right` from the checker command in step 3. The checker reports `LAYOUT` because it needs the vehicle configuration to decide which physical door is the driver’s. Keep the requirements independent when you let a coding agent edit the reader.

Run `make host` again to restore the four-field build. The [target instructions](../README.md#qnx-client) cover the QNX client.
