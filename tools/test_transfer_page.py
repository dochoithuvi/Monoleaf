"""The transfer screen always has a way out; the upload page keeps the shape of a chosen folder."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
screen = (ROOT / "ui/apps/cloud/cloud_screen.cc").read_text()
leave = screen.split("static void LeaveTransfer() {", 1)[1].split("\n}\n", 1)[0]
assert leave.index("RequestStopTransfer();") < leave.index("ScreenNavigateBack();") and "ScreenAlive()" in leave
assert "VkKey_ActiveScreen()" in leave
# Button and keys take the same way.
keys = screen.split("static bool Cloud_OnVkKey(const char* key) {", 1)[1].split("\n}\n", 1)[0]
assert "ScreenNavigateBack" not in keys and keys.count("LeaveTransfer();") == 3
assert "app && st.xfer.pending_index >= 0" in keys and "app && st.data.page > 0" in keys
chrome = screen.split("static void BuildCloudMainChrome(lv_obj_t* scr, lv_coord_t status_height) {", 1)[1].split("\n}\n", 1)[0]
button = chrome.split("MlPillButton(head", 1)[1].split("});", 1)[0]
assert "LeaveTransfer();" in button and "dialog_mask != nullptr" in button

html = (ROOT / "ui/apps/cloud/ap/fileman.html").read_text()
strings = (ROOT / "assets/lang_home.cc").read_text()
for name in ("WEB_FILEMAN_UPLOAD_FOLDER", "WEB_FILEMAN_CHOOSE_FOLDER"):
    assert f"@@{name}@@" in html and name in strings
code = html[html.index("async function readFolder(dir)"):html.index("function splitName(name)")]
parent = html[html.index("function parentOf("):].split("\n}\n", 1)[0] + "\n}\n"
test = r'''
const assert = require("assert"), enc = encodeURIComponent, path = "/";
const nameError = (name) => name.length > 20 ? "too long" : "";
const load = () => {};
function childPath(dir, name) { return dir === "/" ? "/" + name : dir + "/" + name; }
let dirs = new Set(["/", "/books", "/books/Old"]), made = [], truncated = false;
globalThis.fetch = async (url, options) => {
  if (url === "/mkdir") {
    const f = new URLSearchParams(options.body), at = childPath(f.get("path"), f.get("name"));
    if (!dirs.has(f.get("path")) || dirs.has(at)) return {ok: false, text: async () => "refused"};
    dirs.add(at); made.push(at); return {ok: true};
  }
  const at = new URL(url, "http://x").searchParams.get("path");
  if (!dirs.has(at)) return {ok: false, status: 500, text: async () => "Recovery failed"};  // as the device answers
  const items = truncated ? [] : [...dirs].filter(d => d !== "/" && parentOf(d) === at).map(d => ({name: d.slice(d.lastIndexOf("/") + 1), dir: true}));
  if (at === "/books") items.push({name: "a.epub", dir: false});
  return {ok: true, json: async () => ({items, truncated})};
};
const file = (rel) => ({name: rel.split("/").pop(), webkitRelativePath: rel});
(async () => {
  assert.deepEqual(folderPlace(file("S/Một/b.epub"), "/books"), {dest: "/books/S/Một", error: ""});
  assert.deepEqual(folderPlace(file("S/b.epub"), "/"), {dest: "/S", error: ""});
  for (const junk of ["S/.DS_Store", "S/.git/config", "S/Thumbs.db"]) assert.equal(folderPlace(file(junk), "/books"), null);
  assert(folderPlace(file("S/" + "x".repeat(30)), "/books").error && folderPlace(file("x".repeat(30) + "/a"), "/books").error);
  await makeFolders("/books", "/books/S/Một"); await makeFolders("/books", "/books/S/Hai"); await makeFolders("/books", "/books/old");
  assert.deepEqual(made, ["/books/S", "/books/S/Một", "/books/S/Hai"]);  // outer first, each once, OLD is Old
  await assert.rejects(makeFolders("/books", "/books/a.epub/x"));  // a file has that name
  const lists = {};
  assert.equal(await listBelow("/books", "/books/New/Deep", lists), null);
  assert.equal((await listBelow("/books", "/books/S", lists)).items.length, 2);
  knownFolders.clear(); truncated = true;  // a list that is cut off proves nothing: the folder itself is asked
  await makeFolders("/books", "/books/S/Một"); assert.equal(made.length, 3);
  console.log("PASS folder upload: places, folders made once and outer first, junk left out, names that do not fit");
})().catch(e => { console.error(e); process.exit(1); });
'''
print("PASS transfer screen: one way out for the button and every key")
if shutil.which("node"):
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "test.cjs").write_text(parent + code + test)
        subprocess.run(["node", str(Path(tmp) / "test.cjs")], check=True)
else:
    print("SKIP folder upload: node is not installed")
