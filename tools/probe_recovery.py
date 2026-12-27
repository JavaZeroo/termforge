from pathlib import Path
import os, hashlib, json, shutil
from tools.qt_candidate_transfer import prepare
from tools.stage_qt_product import verify_staging, relative_files, sha256_path
src=Path("local/restored")
result=verify_staging(src)
if result["manifest_sha256"]!="924a3d6b8ca196b9f2423cd7a66e154d4008cfc5b82542c3f83b93401cba8d30":
    raise RuntimeError("different product")
archive=json.loads(Path("third_party/qt/manifest.json").read_bytes())["official_binary_archive"]
package=prepare.acquire(Path("local/qt-downloads").resolve(),archive["archive"],archive["url"],archive["bytes"],archive["sha256"],True)
qt=Path("local/test-runtime")
qt.mkdir()
prepare.run_tool(["cmake","-E","tar","xf",str(package),"bin/Qt6Test.dll","plugins/platforms/qoffscreen.dll"],cwd=qt)
for name,expected in [("qt-query-reply-bin","6f9d86cf22d18ba778662fedbb8b641c1838e86377379f08b4e8d27e551fac3d"),
                      ("qt-native-tabs-bin","37a088d456c2a83171b29296e78ec00eb556cb6d98759b996c25a7a685be53b2")]:
    data=Path("local/manifests")/name/"Release/runtime-manifest.json"
    if sha256_path(data)!=expected: raise RuntimeError("probe manifest")
    meta=json.loads(data.read_bytes())
    out=Path("build/qt-cpp")/name/"Release"
    out.mkdir(parents=True)
    for rel,ident in meta["files"].items():
        if rel=="icuuc.dll":
            original=Path(os.environ["SystemRoot"])/"System32"/rel
        elif rel=="Qt6Test.dll":original=qt/"bin"/rel
        elif rel=="platforms/qoffscreen.dll":original=qt/"plugins"/rel
        elif rel.endswith(".exe") and "/" not in rel:original=Path("local/verification")/out/rel
        else:original=src/rel
        target=out/rel
        if not target.resolve().is_relative_to(out.resolve()) or sha256_path(original)!=ident["sha256"]:
            raise RuntimeError("probe file differs: "+rel)
        target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(original,target)
    if set(relative_files(out))!=set(meta["files"]):raise RuntimeError("unexpected files")
    print(name,len(meta["files"]),sha256_path(out/meta["executable"]))
