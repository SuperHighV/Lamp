Import("env")
from pathlib import Path


def load_offsets(path):
    app = ota = None
    for raw in Path(path).read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        tokens = [t.strip() for t in line.split(",")]
        if len(tokens) < 4 or not tokens[3]:
            continue
        typ, subtype, offset = tokens[1], tokens[2], tokens[3]
        if typ == "app" and subtype == "ota_0":
            app = offset
        elif typ == "data" and subtype == "ota":
            ota = offset
    return app, ota


csv = env.subst("$PARTITIONS_TABLE_CSV")
path = Path(csv)
if not path.is_file():
    path = Path(env.subst("$PROJECT_DIR")) / csv
app, ota = load_offsets(path)
if not app or not ota:
    raise SystemExit(f"upload layout: app={app} otadata={ota} in {path}")

env.Replace(ESP32_APP_OFFSET=app)


def shift(offset):
    # Arduino always stages boot_app0.bin at 0xe000. That address sits inside NVS;
    # otadata for this table is the offset from partitions.csv.
    return ota if str(offset).lower() == "0xe000" else offset


flags = env.get("UPLOADERFLAGS")
if flags:
    env.Replace(UPLOADERFLAGS=[shift(item) for item in flags])

images = env.get("FLASH_EXTRA_IMAGES")
if images:
    env.Replace(FLASH_EXTRA_IMAGES=[(shift(off), img) for off, img in images])

print(f"upload layout: app {app}, otadata {ota}")
