// The statistics (stats.hpp): asked for only while the tab is in front.
var stats_active = false, stats_sort = 2, stats_down = true, stats_history = [], stats_memory = [], stats_last;
const stats_input = document.getElementById("statsMs");

function Stats_Ask() {
    const on = stats_active && !document.hidden;
    if (socket !== undefined && socket.readyState === WebSocket.OPEN)
        socket.send(JSON.stringify({ "action": "stats", "content": JSON.stringify({ "on": on ? 1 : 0, "ms": Math.round(Number(stats_input.value) * 1000) || [[_statsMs]] }) }));
}
function Stats_Display(e) {
    displayDefault(e);
    stats_active = true;
    Stats_Ask();
    if (e) updateUrl(e);
}
function Stats_Row(cells, bold) {
    const tr = document.createElement("tr");
    cells.forEach((text, i) => {
        const td = document.createElement("td");
        td.textContent = text;
        if (i || cells.right) td.className = "text-end";
        tr.appendChild(td);
    });
    if (bold) tr.className = "fw-bold";
    return tr;
}
const Stats_Percent = (v) => v.toFixed(1) + " %", Stats_MB = (v) => v < 0 ? "-" : (v / 1048576).toFixed(1) + " MB";

function Stats_Graph(id, values, color) {    // percent, the newest on the right
    const canvas = document.getElementById(id), g = canvas.getContext("2d"), n = 120;
    if (canvas.width != canvas.clientWidth && canvas.clientWidth) canvas.width = canvas.clientWidth;
    const w = canvas.width, h = canvas.height, step = w / (n - 1);
    g.clearRect(0, 0, w, h);
    g.strokeStyle = "#444";
    g.lineWidth = 1;
    for (const y of [0.25, 0.5, 0.75]) { g.beginPath(); g.moveTo(0, h * y); g.lineTo(w, h * y); g.stroke(); }
    g.strokeStyle = color;
    g.lineWidth = 2;
    g.beginPath();
    values.forEach((v, i) => { const x = w - (values.length - 1 - i) * step, y = h - 1 - v / 100 * (h - 2); i ? g.lineTo(x, y) : g.moveTo(x, y); });
    g.stroke();
}
function Stats_Filter(programs) {             // "a,b": every program with a or b in its name
    const words = document.getElementById("statsFilter").value.toLowerCase().split(",").map((w) => w.trim()).filter((w) => w);
    return words.length ? programs.filter((p) => words.some((w) => p[1].toLowerCase().includes(w))) : programs;
}
function Stats_Show() {
    const d = stats_last;
    if (!d) return;
    document.getElementById("statsTotal").textContent = d.total < 0 ? "-" : Stats_Percent(d.total);
    document.getElementById("statsMemory").textContent = d.all ? Stats_MB(d.all - d.free) + " / " + Stats_MB(d.all) : "-";
    document.getElementById("statsGroups").replaceChildren(...d.groups.map((p) => Stats_Row([p.name, p.budget + " %", Stats_Percent(p.now), Stats_Percent(p.second), Stats_Percent(p.ten)])));
    const shown = Stats_Filter(d.programs), sum = document.getElementById("statsSum");
    const sorted = shown.slice().sort((a, b) => {
        const x = a[stats_sort], y = b[stats_sort], o = typeof x == "string" ? x.localeCompare(y) : x - y;
        return (stats_down ? -o : o) || b[2] - a[2] || a[0] - b[0];
    });
    document.getElementById("statsPrograms").replaceChildren(...sorted.map((p) => Stats_Row([p[1], p[0], Stats_Percent(p[2]), p[3], p[4], Stats_MB(p[5])], p[0] == d.own)));
    sum.classList.toggle("d-none", shown.length == d.programs.length);
    if (shown.length != d.programs.length) {
        const row = Stats_Row(["[[Together]]", shown.length, Stats_Percent(shown.reduce((v, p) => v + p[2], 0)), "", shown.reduce((v, p) => v + p[4], 0), Stats_MB(shown.reduce((v, p) => v + Math.max(p[5], 0), 0))]);
        sum.replaceChildren(...row.children);
    }
    const rows = d.pictures.map((p, i) => Stats_Row(Object.assign([i ? p[0] - d.pictures[i - 1][0] : "", p[1], p[2], p[3], p[4], p[5], p[6], p[7]], { right: true })));
    document.getElementById("statsPictures").replaceChildren(...rows.reverse());
    Stats_Graph("statsGraph", stats_history, "#4caf50");
    Stats_Graph("statsMemoryGraph", stats_memory, "#42a5f5");
}
for (const th of document.querySelectorAll("#statsHead th")) th.addEventListener("click", () => {
    const col = Number(th.dataset.col);
    stats_down = col == stats_sort ? !stats_down : col != 1 && col != 0;
    stats_sort = col;
    Stats_Show();
});
stats_input.value = [[_statsMs]] / 1000;
stats_input.addEventListener("change", Stats_Ask);
document.getElementById("statsFilter").addEventListener("input", Stats_Show);
document.addEventListener("visibilitychange", Stats_Ask);
cbDisplayDefault.push((e) => {
    if (!stats_active) return;
    stats_active = false;
    Stats_Ask();
});
cbSocketOnOpen.push((event) => { if (stats_active) Stats_Ask(); });
cbSocketOnMessage.push((event) => {
    if (typeof event.data != "string" || !event.data.startsWith('{"action":"stats"')) return;
    stats_last = JSON.parse(event.data).data;
    if (stats_last.total >= 0) stats_history.push(stats_last.total);
    if (stats_last.all) stats_memory.push(100 - 100 * stats_last.free / stats_last.all);
    for (const values of [stats_history, stats_memory]) if (values.length > 120) values.shift();
    if (stats_active) Stats_Show();
});
