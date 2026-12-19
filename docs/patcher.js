import { files } from "./release.js";
import { inflate, readBundle, updateZip } from "./archive.js";

const $ = id => document.getElementById(id);
const picker = $("picker"), choose = $("choose"), save = $("save"), reset = $("reset");
const status = $("status");
const selected = new Map();
let epoch = 0, url = null;
const supported = window.isSecureContext && crypto.subtle && window.DecompressionStream;

function message(text, state = "") {
  status.className = state;
  status.textContent = text;
}
function display() {
  for (const file of files) {
    const row = $(file.component);
    const ok = selected.has(file);
    row.classList.toggle("valid", ok);
    row.querySelector("span").textContent = ok ? "Verified" : "Waiting";
  }
  reset.hidden = !selected.size;
}
function clearLink() {
  if (url) URL.revokeObjectURL(url);
  url = null;
  save.removeAttribute("href");
  save.setAttribute("aria-disabled", "true");
  $("result").hidden = true;
}
function clear() {
  epoch++;
  selected.clear();
  clearLink();
  display();
  message("Select both files to create one SD card ZIP.");
}
async function sha256(data) {
  const hash = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
  return Array.from(hash, b => b.toString(16).padStart(2, "0")).join("");
}

async function validate(input) {
  const bytes = [];
  if (input.length === 1 && /\.zip$/i.test(input[0].name)) {
    if (input[0].size > 32 * 1024 * 1024) throw new Error("ZIP exceeds 32 MB. Choose the two original SFL files instead.");
    bytes.push(...await readBundle(new Uint8Array(await input[0].arrayBuffer()), files));
  } else {
    if (input.length > 2 || input.some(f => !/\.sfl$/i.test(f.name)))
      throw new Error("Choose one Yaesu ZIP or only the MAIN and DISPLAY .SFL files.");
    for (const f of input) {
      if (!files.some(item => item.inputSize === f.size))
        throw new Error("Wrong file size. Use the original February 2024 MAIN and DISPLAY files, before any modifications.");
      bytes.push(new Uint8Array(await f.arrayBuffer()));
    }
  }
  const pending = new Map();
  for (const data of bytes) {
    const digest = await sha256(data);
    const match = files.find(file => file.inputHash === digest);
    if (!match) throw new Error("File verification failed. Download fresh originals from Yaesu and try again.");
    if (pending.has(match)) throw new Error("Duplicate " + match.component + ". Select MAIN and DISPLAY once each.");
    pending.set(match, data);
  }
  return pending;
}

async function patch(file, input) {
  // Only the static release paths are requested. No selected file or filename is sent.
  const response = await fetch(file.delta, { credentials: "omit", redirect: "error" });
  if (!response.ok) throw new Error("Patch unavailable. Check your connection and try again.");
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (await sha256(bytes) !== file.deltaHash) throw new Error("Patch integrity check failed. Refresh the page.");
  const output = await inflate(bytes, "gzip", file.size);
  for (let i = 0; i < input.length; i++) output[i] ^= input[i];
  if (await sha256(output) !== file.outputHash) throw new Error("Update verification failed. No files were generated.");
  return output;
}

async function accept(input) {
  if (!supported || !input.length) return;
  const ticket = ++epoch;
  clearLink();
  if (selected.size === files.length) selected.clear();
  display();
  reset.hidden = false;
  message("Checking original files…");
  try {
    const valid = await validate(input);
    if (ticket !== epoch) return;
    for (const [file, data] of valid) selected.set(file, data);
    display();
    const missing = files.find(f => !selected.has(f));
    if (missing) return message("Now select the original " + missing.component + " file.");
    message("Building and verifying both update files…");
    const results = await Promise.all(files.map(file => patch(file, selected.get(file))));
    if (ticket !== epoch) return;
    const zip = updateZip(files, results);
    url = URL.createObjectURL(zip);
    save.href = url;
    save.setAttribute("aria-disabled", "false");
    message("Both firmware files verified. Your ZIP is ready.", "success");
    $("result").hidden = false;
  } catch (e) {
    if (ticket !== epoch) return;
    clear();
    const detail = e instanceof TypeError || e instanceof RangeError ?
      "Could not read the firmware or load the patch. Check your connection, or select the extracted SFL files." : e.message;
    message(detail, "error");
  }
}

if (!supported) {
  choose.disabled = true;
  message("Open the HTTPS site in a current browser with secure hashing and decompression support.", "error");
}
choose.addEventListener("click", () => picker.click());
picker.addEventListener("change", () => {
  const input = [...picker.files];
  picker.value = "";
  accept(input);
});
reset.addEventListener("click", () => { clear(); choose.focus(); });
document.addEventListener("dragover", e => {
  e.preventDefault();
  choose.classList.add("drag");
});
document.addEventListener("dragleave", e => {
  if (!e.relatedTarget) choose.classList.remove("drag");
});
document.addEventListener("drop", e => {
  e.preventDefault();
  choose.classList.remove("drag");
  accept([...e.dataTransfer.files]);
});

// A static illustrative spectrum, independent of selected files and radio data.
function drawScope() {
  const canvas = $("trace");
  const w = canvas.clientWidth, h = canvas.clientHeight;
  const scale = Math.min(3, window.devicePixelRatio || 1);
  canvas.width = w * scale;
  canvas.height = h * scale;
  const ctx = canvas.getContext("2d");
  ctx.scale(scale, scale);
  ctx.lineWidth = 1;
  ctx.strokeStyle = "#233037";
  for (let j = 0; j <= 10; j++) {
    ctx.beginPath(); ctx.moveTo(w*j/10, 0); ctx.lineTo(w*j/10, h); ctx.stroke();
  }
  for (let j = 1; j <= 5; j++) {
    ctx.beginPath(); ctx.moveTo(0, h*j/6); ctx.lineTo(w, h*j/6); ctx.stroke();
  }
  const peaks = [[.14,.19,.009],[.27,.33,.015],[.32,.12,.004],[.428,.2,.012],
    [.542,.19,.012],[.578,.35,.012],[.60,.65,.009],[.62,.40,.013],[.716,.12,.007],
    [.786,.36,.005],[.803,.21,.006],[.86,.13,.003],[.913,.17,.011]];
  const path = new Path2D();
  for (let i = 0; i <= w*2; i++) {
    const x = i/(w*2);
    let y = .166 + .012*Math.sin(i*.075) + .024*Math.sin(i*2.81) + .017*Math.cos(i*.97) + .037*Math.sin(i*11.2)*Math.cos(i*3.75);
    for (const [center, amp, spread] of peaks) y += amp/(1 + ((x-center)/spread)**2);
    path.lineTo(i/2, h*(1-y));
  }
  ctx.strokeStyle = "#62d7bd"; ctx.lineWidth = 1.2; ctx.stroke(path);
  path.lineTo(w, h); path.lineTo(0, h);
  const gradient = ctx.createLinearGradient(0,0,0,h);
  gradient.addColorStop(0, "#41e6be7a"); gradient.addColorStop(1, "#41e6be05");
  ctx.fillStyle = gradient; ctx.fill(path);
  ctx.fillStyle = "#ffb36e"; ctx.fillRect(.6*w, 0, 1, h);
}
drawScope();
window.addEventListener("resize", drawScope);
