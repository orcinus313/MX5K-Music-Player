#pragma once

// The page that the browser gets. It loads nothing from anywhere else.
inline const char* const transferPage = R"page(<!DOCTYPE html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>MX5K Player</title>
<style>
:root { color-scheme: dark; }
* { box-sizing: border-box; }
body { margin: 0; background: #0c1118; color: #ecf3fa; font: 16px/1.6 system-ui, sans-serif; }
main { max-width: 640px; margin: 0 auto; padding: 24px 16px 48px; }
h1 { font-size: 1.25rem; margin: 0 0 20px; }
p { margin: 0 0 12px; }
.note { color: #abbed0; font-size: .9rem; }
.panel { background: #161f2b; border-radius: 10px; padding: 20px; margin-bottom: 16px; }
.row { display: flex; gap: 10px; flex-wrap: wrap; }
input[type=text] { font: inherit; font-size: 1.6rem; letter-spacing: .3em; width: 7em; padding: 8px 12px;
  color: inherit; background: #0c1118; border: 2px solid #334759; border-radius: 8px; }
button { font: inherit; min-height: 48px; padding: 8px 20px; color: #ecf3fa; background: #24494e; border: 2px solid #6bdbc3;
  border-radius: 8px; cursor: pointer; }
button.main { background: #6bdbc3; color: #0c1118; }
button:disabled { opacity: .45; cursor: default; }
:focus-visible { outline: 3px solid #ecf3fa; outline-offset: 2px; }
#drop { border: 2px dashed #334759; text-align: center; padding: 28px 16px; }
#drop.over { border-color: #6bdbc3; background: #1a2533; }
#drop .row { justify-content: center; }
progress { width: 100%; height: 14px; accent-color: #6bdbc3; }
#name { overflow-wrap: anywhere; }
#problem { color: #ffb4a6; }
ul { margin: 8px 0 0; padding-left: 1.2em; overflow-wrap: anywhere; }
[hidden] { display: none !important; }
</style>
</head>
<body>
<main>
<h1>MX5K Player</h1>
<form class="panel" id="login">
  <p><label for="pin" data-t="pin"></label></p>
  <div class="row">
    <input type="text" id="pin" inputmode="numeric" maxlength="4" autocomplete="off" required>
    <button class="main" data-t="connect"></button>
  </div>
</form>
<section id="work" hidden>
  <div class="panel" id="drop">
    <p id="dropText" data-t="drop"></p>
    <div class="row">
      <button type="button" class="main" id="pickFiles" data-t="files"></button>
      <button type="button" id="pickFolder" data-t="folder"></button>
    </div>
    <input type="file" id="files" multiple accept=".flac,.mp3,.m4a,.aac,.ogg,.opus,.wav,.aif,.aiff,.jpg,.jpeg,.png,audio/*" hidden>
    <input type="file" id="folder" webkitdirectory hidden>
  </div>
  <p class="note" data-t="kinds"></p>
</section>
<section class="panel" id="run" hidden>
  <p id="head" role="status"></p>
  <progress id="bar" max="1" value="0"></progress>
  <p id="name" class="note"></p>
  <button type="button" id="cancel" data-t="cancel"></button>
  <ul id="failed"></ul>
</section>
<p id="problem" role="alert"></p>
</main>
<script>
"use strict";
const ja = {
  pin: "本体の画面に出ている4桁の番号", connect: "つなぐ", drop: "ここに音楽ファイルかフォルダをドロップ",
  files: "ファイルを選ぶ", folder: "フォルダを選ぶ", cancel: "中止",
  kinds: "送れるのは、FLAC、MP3、M4A、AAC、Ogg、Opus、WAV、AIFFの曲と、JPEG、PNGの画像です。同じ名前のファイルがあるときは、上書きせずに飛ばします。フォルダに入っていないファイルは、Transferフォルダに入ります。",
  wrong: "番号が違います", blocked: "番号の間違いが続いたため、受け付けを止めました。本体で転送の画面を開き直してください。",
  gone: "本体につながりません。本体で転送の画面が開いているか、同じWi-Fiにつながっているかを確かめてください。",
  again: "本体の画面が開き直されました。新しい番号を入れてください。",
  checking: "調べています…", nothing: "送れるファイルがありません",
  space: (need, have) => `空き容量が足りません（必要 ${need}、空き ${have}）。何も送っていません。`,
  sending: (n, of) => `送信中 ${n} / ${of}　この画面を閉じないでください`,
  done: (n) => `終わりました　保存 ${n}`, stopped: (n) => `中止しました　保存 ${n}`, skipped: (n) => `、同じ名前があり飛ばしたもの ${n}`,
  others: (n) => `、対象外 ${n}`, errors: (n) => `、失敗 ${n}`,
  e_space: "空き容量が足りません", e_size: "大きすぎます", e_name: "使えない名前です", e_empty: "空のファイルです",
  e_write: "カードに書き込めません", e_busy: "ほかの転送が続いています", e_lost: "送れませんでした"
};
const en = {
  pin: "The 4-digit number on the player's screen", connect: "Connect", drop: "Drop songs or folders here",
  files: "Choose files", folder: "Choose a folder", cancel: "Stop",
  kinds: "You can send FLAC, MP3, M4A, AAC, Ogg, Opus, WAV and AIFF songs, and JPEG and PNG pictures. A file whose name is already there is skipped, never replaced. Files without a folder go into the folder Transfer.",
  wrong: "That is not the number", blocked: "Too many wrong numbers. Close the transfer screen on the player and open it again.",
  gone: "Cannot reach the player. Check that its transfer screen is open and that both are on the same Wi-Fi.",
  again: "The player's screen was opened again. Enter the new number.",
  checking: "Checking…", nothing: "There is nothing to send",
  space: (need, have) => `Not enough room (${need} needed, ${have} free). Nothing was sent.`,
  sending: (n, of) => `Sending ${n} / ${of}. Keep this page open`,
  done: (n) => `Done. Saved: ${n}`, stopped: (n) => `Stopped. Saved: ${n}`, skipped: (n) => `, already there: ${n}`,
  others: (n) => `, other kinds: ${n}`, errors: (n) => `, failed: ${n}`,
  e_space: "not enough room", e_size: "too large", e_name: "the name cannot be used", e_empty: "the file is empty",
  e_write: "cannot write to the card", e_busy: "another transfer is going on", e_lost: "could not be sent"
};
const t = navigator.language.startsWith("ja") ? ja : en;
document.documentElement.lang = t === ja ? "ja" : "en";
for (const e of document.querySelectorAll("[data-t]")) e.textContent = t[e.dataset.t];
const $ = (id) => document.getElementById(id);
let token = sessionStorage.getItem("token") || "", busy = false, stop = false, request = null;

const problem = (text) => { $("problem").textContent = text; };
const size = (n) => n >= 1 << 30 ? (n / (1 << 30)).toFixed(1) + " GB" : Math.ceil(n / (1 << 20)) + " MB";
const wait = (ms) => new Promise((done) => setTimeout(done, ms));
function show() {
  $("login").hidden = !!token;
  $("work").hidden = !token;
  if (!token) $("pin").focus();
}
function forget() {
  token = "";
  sessionStorage.removeItem("token");
  show();
}
$("login").addEventListener("submit", async (event) => {
  event.preventDefault();
  problem("");
  try {
    const answer = await fetch("/login", {method: "POST", body: $("pin").value.normalize("NFKC").trim()});
    const text = await answer.text();
    if (!answer.ok) { problem(t[text] || t.wrong); $("pin").select(); return; }
    token = text;
    sessionStorage.setItem("token", token);
    $("pin").value = "";
    show();
  } catch { problem(t.gone); }
});

// One file. Resolves to the word of the player, or to "lost".
function send(item, n, of, moved) {
  return new Promise((done) => {
    const xhr = request = new XMLHttpRequest();
    xhr.open("PUT", `/upload?path=${encodeURIComponent(item.path)}&n=${n}&of=${of}`);
    xhr.setRequestHeader("X-Token", token);
    xhr.upload.onprogress = (e) => moved(e.loaded);
    xhr.onload = () => done(xhr.responseText || "lost");
    xhr.onerror = xhr.onabort = () => done("lost");
    xhr.send(item.file);
  });
}
async function check(items) {
  let free = 0;
  for (let i = 0; i < items.length; i += 500) {
    const part = items.slice(i, i + 500);
    const answer = await fetch("/check", {method: "POST", headers: {"X-Token": token},
      body: part.map((item) => item.path.replace(/[\r\n]/g, "_")).join("\n")});
    if (answer.status === 403) throw "login";
    const lines = (await answer.text()).split("\n");
    free = Number(lines[0]);
    part.forEach((item, k) => { item.state = lines[k + 1]; });
  }
  return free;
}
async function transfer(items) {
  if (busy || !token) return;
  problem("");
  if (!items.length) { problem(t.nothing); return; }
  busy = true;
  stop = false;
  let saved = 0, skipped = 0, others = 0, errors = 0, before = 0;
  for (const b of [$("pickFiles"), $("pickFolder")]) b.disabled = true;
  $("failed").textContent = "";
  $("name").textContent = "";
  $("bar").value = 0;
  $("run").hidden = $("cancel").hidden = $("bar").hidden = false;
  $("head").textContent = t.checking;
  const fail = (item, word) => {
    ++errors;
    const li = document.createElement("li");
    li.textContent = item.path + " — " + (t["e_" + word] || t.e_lost);
    $("failed").append(li);
  };
  try {
    // A Mac takes letters apart that everything else keeps together.
    for (const item of items) item.path = item.path.normalize("NFC");
    const free = await check(items);
    const todo = [];
    for (const item of items) {
      if (item.state === "new") todo.push(item);
      else if (item.state === "exists") ++skipped;
      else if (item.state === "type" || item.path.split("/").some((part) => part.startsWith("."))) ++others;
      else fail(item, item.state);
    }
    const all = todo.reduce((sum, item) => sum + item.file.size, 0);
    if (all > free) {
      $("run").hidden = true;
      problem(t.space(size(all), size(free)));
      return;
    }
    for (let i = 0; i < todo.length && !stop; ++i) {
      const item = todo[i];
      $("head").textContent = t.sending(i + 1, todo.length);
      $("name").textContent = item.path;
      const moved = (n) => { $("bar").value = all ? (before + Math.min(n, item.file.size)) / all : 0; };
      let word = "lost";
      // The player may need a while to give up a connection that broke.
      for (let turn = 0, lost = 0; turn < 25 && !stop; ++turn) {
        word = await send(item, i + 1, todo.length, moved);
        if (word === "lost" && ++lost >= 3 || word !== "lost" && word !== "busy") break;
        await wait(2000);
      }
      if (word === "login") throw word;
      if (word === "saved") ++saved;
      else if (word === "exists") ++skipped;
      else if (!stop) fail(item, word);
      if (word === "lost" && !stop) { problem(t.gone); break; }
      if (word === "space") break;
      before += item.file.size;
      moved(0);
    }
  } catch (reason) {
    if (reason === "login") { forget(); problem(t.again); }
    else problem(t.gone);
  } finally {
    busy = false;
    request = null;
    for (const b of [$("pickFiles"), $("pickFolder")]) b.disabled = false;
    $("cancel").hidden = $("bar").hidden = true;
    $("name").textContent = "";
    $("head").textContent = (stop ? t.stopped : t.done)(saved) + (skipped ? t.skipped(skipped) : "") +
      (others ? t.others(others) : "") + (errors ? t.errors(errors) : "");
  }
}

$("pickFiles").onclick = () => $("files").click();
$("pickFolder").onclick = () => $("folder").click();
$("cancel").onclick = () => { stop = true; if (request) request.abort(); };
const loose = (file) => ({file, path: "Transfer/" + file.name});
for (const id of ["files", "folder"]) $(id).onchange = (event) => {
  const items = [...event.target.files].map((file) => file.webkitRelativePath ? {file, path: file.webkitRelativePath} : loose(file));
  event.target.value = "";
  transfer(items);
};
// Phones have no folders to choose and nothing to drop.
if (matchMedia("(pointer: coarse)").matches || !("webkitdirectory" in $("folder"))) {
  $("pickFolder").hidden = true;
  $("dropText").hidden = true;
}
async function walk(entry, items) {
  if (entry.isFile) {
    const file = await new Promise((done) => entry.file(done, () => done(null)));
    if (file) items.push(entry.fullPath.lastIndexOf("/") > 0 ? {file, path: entry.fullPath.slice(1)} : loose(file));
    return;
  }
  const reader = entry.createReader();
  for (;;) {  // A browser gives a hundred at a time.
    const part = await new Promise((done) => reader.readEntries(done, () => done([])));
    if (!part.length) return;
    for (const one of part) await walk(one, items);
  }
}
addEventListener("dragover", (event) => { event.preventDefault(); $("drop").classList.add("over"); });
addEventListener("dragleave", (event) => { if (!event.relatedTarget) $("drop").classList.remove("over"); });
addEventListener("drop", async (event) => {
  event.preventDefault();
  $("drop").classList.remove("over");
  const entries = [...event.dataTransfer.items].map((item) => item.webkitGetAsEntry && item.webkitGetAsEntry()).filter(Boolean);
  const files = [...event.dataTransfer.files];
  const items = [];
  if (entries.length) for (const entry of entries) await walk(entry, items);
  else items.push(...files.map(loose));
  transfer(items);
});
addEventListener("beforeunload", (event) => { if (busy) event.preventDefault(); });
show();
</script>
</body>
</html>
)page";
