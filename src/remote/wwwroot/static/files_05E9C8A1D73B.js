// The head unit's files: folders, downloads, uploads; and new versions of the plugin (the Updates tab).
var files_path = "/fs/ram3", files_names = new Map(), files_asked = 0;

function Files_Upload(url, file, name, area) {     // resolves to { ok, message }
    const line = document.createElement("div"), bar = document.createElement("div"), fill = document.createElement("div"), text = document.createElement("div");
    bar.className = "progress";
    fill.className = "progress-bar";
    bar.appendChild(fill);
    text.textContent = name;
    line.append(text, bar);
    area.prepend(line);
    return new Promise((resolve) => {
        const xhr = new XMLHttpRequest();
        const end = (result) => {
            fill.style.width = "100%";
            fill.classList.add(result.ok ? "bg-success" : "bg-danger");
            text.textContent = name + (result.message ? ": " + result.message : "");
            resolve(result);
        };
        xhr.open("POST", url);
        xhr.upload.onprogress = (e) => { if (e.lengthComputable) fill.style.width = (100 * e.loaded / e.total) + "%"; };
        xhr.onload = () => {
            let result = { ok: false, message: xhr.status + " " + xhr.statusText };
            try { if (xhr.status == 200) result = JSON.parse(xhr.responseText); } catch (e) { }
            end(result);
        };
        xhr.onerror = () => end({ ok: false, message: "[[No connection to the car.]]" });
        xhr.send(file);
    });
}
const Files_Join = (folder, name) => (folder == "/" ? "" : folder) + "/" + name;
function Files_Size(n) {
    const units = ["B", "KB", "MB", "GB"];
    let i = 0;
    while (n >= 1024 && i < 3) { n /= 1024; ++i; }
    return (i ? n.toFixed(1) : n) + " " + units[i];
}
function Files_Row(entry) {
    const [name, kind, size, date, mode] = entry, tr = document.createElement("tr"), path = Files_Join(files_path, name);
    const cell = (text, more) => { const td = document.createElement("td"); td.textContent = text; td.className = "text-end text-nowrap " + (more || ""); return td; };
    const first = document.createElement("td"), icon = document.createElement("i");
    icon.className = "fa-solid fa-fw me-2 " + (kind == "d" ? "fa-folder text-warning" : kind == "f" ? "fa-file text-secondary" : "fa-gear text-secondary");
    const special = /^\/(dev|proc)(\/|$)/.test(path), link = document.createElement(kind == "d" || (kind == "f" && !special) || files_path.startsWith("/dev") ? "a" : "span");
    link.textContent = name;
    if (link.tagName == "A") {
        link.href = kind == "f" ? "/download?path=" + encodeURIComponent(path) : "#";
        if (kind == "f") link.download = name;
        else link.addEventListener("click", (e) => { e.preventDefault(); Files_Open(path); });
    }
    first.append(icon, link);
    tr.append(first, cell(kind == "f" ? Files_Size(size) : ""), cell(date > 0 ? new Date(date * 1000).toLocaleString() : "", "d-none d-md-table-cell"),
        cell(mode ? mode.toString(8) : "", "d-none d-md-table-cell font-monospace"));
    return tr;
}
async function Files_Open(path) {
    const asked = ++files_asked, error = document.getElementById("filesError");
    let d = { error: "[[No connection to the car.]]" };
    document.getElementById("filesArea").style.opacity = 0.5;
    try {
        // origin: without a login in the page's address, which fetch() refuses
        const r = await fetch(window.location.origin + "/folder?path=" + encodeURIComponent(path), { cache: "no-store" });
        d = r.ok ? await r.json() : { error: r.status + " " + r.statusText };
    } catch (e) { }
    if (asked != files_asked) return;           // another one has been opened meanwhile
    document.getElementById("filesArea").style.opacity = 1;
    error.classList.toggle("d-none", !d.error);
    error.textContent = path + ": " + d.error;
    if (d.error) return;
    files_path = document.getElementById("filesPath").value = d.path;
    files_names = new Map(d.entries.map((e) => [e[0], e[1]]));
    const order = (e) => e[1] == "d" ? 0 : 1;
    document.getElementById("filesList").replaceChildren(...d.entries.sort((a, b) => order(a) - order(b) || a[0].localeCompare(b[0])).map(Files_Row));
    document.getElementById("filesFree").textContent = d.free >= 0 ? "[[Free here:]] " + Files_Size(d.free) : "";
}
async function Files_Send(files) {
    const folder = files_path, program = document.getElementById("filesProgram").checked ? "&program=auto" : "", log = document.getElementById("filesLog");
    const there = files.filter((f) => files_names.has(f.name)).map((f) => f.name);
    if (there.length && !(await Ui_Confirm("[[Replace what is there already?]]\n\n" + there.join("\n")))) return;
    log.replaceChildren();
    for (const file of files) await Files_Upload("/upload?path=" + encodeURIComponent(Files_Join(folder, file.name)) + program, file, file.name, log);
    if (folder == files_path) Files_Open(folder);
}
function Files_Display(e) {
    displayDefault(e);
    Files_Open(files_path);
    if (e) updateUrl(e);
}
document.getElementById("filesGo").addEventListener("submit", (e) => { e.preventDefault(); Files_Open(document.getElementById("filesPath").value.trim() || "/"); });
document.getElementById("filesUp").addEventListener("click", () => Files_Open(files_path + "/.."));
document.getElementById("filesUpload").addEventListener("click", () => document.getElementById("filesInput").click());
document.getElementById("filesInput").addEventListener("change", (e) => { const files = [...e.target.files]; e.target.value = ""; if (files.length) Files_Send(files); });
document.getElementById("filesArea").addEventListener("dragover", (e) => e.preventDefault());
document.getElementById("filesArea").addEventListener("drop", (e) => { e.preventDefault(); const files = [...e.dataTransfer.files]; if (files.length) Files_Send(files); });

// ---- updates: what the car needs, cut out of the installer's zip (Windows' or Python's: both have a folder payload/). A zip ends
// with where its list is; each entry of the list: how it is packed, packed and plain size, the name, where it is; numbers from the
// low byte on. The car takes each file packed with zlib, so they are unpacked and packed again here.
async function Updates_Package(file) {       // resolves to { version, files, blob }; throws what is wrong
    const not = "[[This is not an installer of NBT Android Auto / CarPlay, or one this page cannot read.]]";
    const read = async (from, length) => new DataView(await file.slice(from, from + length).arrayBuffer());
    const tail = Math.max(0, file.size - 65557), end = await read(tail, 65557), parts = new Map();
    let at = end.byteLength - 22;
    while (at >= 0 && end.getUint32(at) != 0x504B0506) --at;
    if (at < 0) throw not;
    const toc = await read(end.getUint32(at + 16, true), end.getUint32(at + 12, true));
    for (let i = 0; i + 46 <= toc.byteLength && toc.getUint32(i) == 0x504B0102;) {
        const n = toc.getUint16(i + 28, true), [, name] = new TextDecoder().decode(new Uint8Array(toc.buffer, i + 46, n)).split("/payload/");
        parts.set(name, { packed: toc.getUint16(i + 10, true), length: toc.getUint32(i + 20, true), size: toc.getUint32(i + 24, true), at: toc.getUint32(i + 42, true) });
        i += 46 + n + toc.getUint16(i + 30, true) + toc.getUint16(i + 32, true);
    }
    const plain = async (p) => {
        const head = await read(p.at, 30), from = p.at + 30 + head.getUint16(26, true) + head.getUint16(28, true);
        const data = file.slice(from, from + p.length).stream();
        return p.packed ? data.pipeThrough(new DecompressionStream("deflate-raw")) : data;
    };
    if (!parts.has("manifest.json")) throw not;
    const manifest = JSON.parse(await new Response(await plain(parts.get("manifest.json"))).text());
    if (manifest.layout != "slots") throw not;
    let head = "NBTUPDATE2\nversion " + manifest.version + "\n";
    const blobs = [];
    for (const f of manifest.files) {
        const p = parts.get(f.source);
        if (!p || p.size != f.size) throw not;
        const blob = await new Response((await plain(p)).pipeThrough(new CompressionStream("deflate"))).blob();
        head += f.mode + " " + f.size + " " + f.sha256 + " " + blob.size + " " + f.target + "\n";
        blobs.push(blob);
    }
    return { version: manifest.version, files: blobs.length, blob: new Blob([head + "\n", ...blobs]) };
}
var updates_package;
function Updates_Busy(busy) { document.getElementById("updateButton").disabled = busy || !updates_package; }
document.getElementById("fileInput").addEventListener("change", async (e) => {
    const file = e.target.files[0], text = document.getElementById("updateVersion");
    updates_package = undefined;
    Updates_Busy(true);
    text.textContent = "";
    if (!file) return;
    try {
        updates_package = await Updates_Package(file);
        text.textContent = "[[In this file:]] " + updates_package.version + " (" + updates_package.files + " [[files]], " + Files_Size(updates_package.blob.size) + ")";
    } catch (error) { text.textContent = typeof error == "string" ? error : "[[This is not an installer of NBT Android Auto / CarPlay, or one this page cannot read.]] (" + error + ")"; }
    Updates_Busy(false);
});
document.getElementById("updateForm").addEventListener("submit", async (event) => {
    event.preventDefault();
    const slot = document.getElementById("updateSlot").value, running = "[[_slotRunning]]";
    const srm = document.getElementById("updateSrm").checked;
    const ask = slot && slot == running ? "[[This slot is the one that runs now: its version is replaced. If the new one does not start, only the version in the other slot is left. Install into it all the same?]]" : "[[Install this version? The one running now stays until the head unit is restarted.]]";
    if (!updates_package || !(await Ui_Confirm(ask + "\n\n" + updates_package.version + (srm ? "\n\nSRM" : "")))) return;
    Updates_Busy(true);
    document.getElementById("updateLog").textContent = "";
    document.getElementById("updateFile").replaceChildren();
    const query = (slot ? "?slot=" + slot : "") + (srm ? (slot ? "&" : "?") + "srm=1" : "");
    const result = await Files_Upload("/update" + query, updates_package.blob, updates_package.version, document.getElementById("updateFile"));
    if (!result.ok) Updates_Busy(false);
});
document.getElementById("updateUninstall").addEventListener("click", async () => {
    if (!(await Ui_Confirm("[[Uninstall Android Auto from the head unit? On the next restart all its files and the SRM support are removed.]]"))) return;
    let d = { ok: false, message: "[[No answer.]]" };
    try {
        const r = await fetch(window.location.origin + "/uninstall", { method: "POST" });
        try { d = await r.json(); } catch (e) { }
        if (!r.ok) d = { ok: false, message: d.message || (r.status + " " + r.statusText) };
    } catch (e) { }
    const result = document.getElementById("updateResult");
    result.className = "alert mt-3 " + (d.ok ? "alert-success" : "alert-danger");
    result.textContent = d.ok ? "[[Uninstall queued. Restart the head unit.]]" : d.message;
    if (d.ok) document.getElementById("updateReboot").classList.remove("d-none");
});
cbSocketOnMessage.push((event) => {
    if (typeof event.data != "string" || !event.data.startsWith('{"action":"update"')) return;
    const d = JSON.parse(event.data).data, log = document.getElementById("updateLog"), result = document.getElementById("updateResult");
    log.textContent = d.lines.join("\n");
    log.scrollTop = log.scrollHeight;
    log.classList.toggle("d-none", !d.lines.length);
    Updates_Busy(d.state == "runs");
    result.className = "alert mt-3 " + (d.state == "done" ? "alert-success" : d.state == "failed" ? "alert-danger" : "d-none");
    result.textContent = d.state == "done" ? "[[Installed. It runs after the next restart of the head unit:]] " + d.message : d.message;
    document.getElementById("updateReboot").classList.toggle("d-none", d.state != "done");
});
