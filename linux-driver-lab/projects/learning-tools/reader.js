"use strict";

const data = JSON.parse(document.getElementById("lesson-data").textContent);
const get = (id) => document.getElementById(id);
let chapterIndex = 0;
let stepIndex = 0;
let continuous = false;
let rendered = false;
history.scrollRestoration = "manual";

function element(tag, text, className) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (className) node.className = className;
  return node;
}

function address(chapter, step) {
  return `#${chapter.id}-step-${step + 1}`;
}

function sourceLink(source) {
  const link = element("a", `查看源码 L${source.line}–${source.end_line}`);
  link.href = source.href;
  link.target = "_blank";
  link.rel = "noopener";
  return link;
}

function stepBody(step, index) {
  const article = element("article", undefined, "step-body");
  article.append(element("h2", `${index + 1}. ${step.title}`));
  article.append(element("p", `${step.source.file} · ${step.source.symbol}`, "location"));
  article.append(element("p", step.explain, "step-explain"));
  const io = element("div", undefined, "io");
  for (const [title, value] of [["进入这一步", step.input], ["完成这一步", step.output]]) {
    const block = element("div");
    block.append(element("h3", title), element("p", value));
    io.append(block);
  }
  article.append(io, element("div", step.state, "state"));
  for (const item of step.principles) {
    const section = element("section", undefined, "principle");
    section.append(element("h3", item.title), element("p", item.text));
    if (item.flow) section.append(element("pre", item.flow));
    article.append(section);
  }
  const label = element("div", undefined, "code-label");
  label.append(element("span", "当前源码节选"), sourceLink(step.source));
  const pre = element("pre");
  pre.append(element("code", step.source.code));
  article.append(label, pre, element("p", step.warning, "warning"));
  article.append(element("p", `接下来：${step.next}`, "handoff"));
  return article;
}

function navigation() {
  get("chapters").replaceChildren();
  data.chapters.forEach((chapter, ci) => {
    const block = element("div");
    const link = element("a", `${chapter.id}  ${chapter.title}`, "chapter-link");
    link.href = address(chapter, 0);
    if (ci === chapterIndex) link.setAttribute("aria-current", "page");
    block.append(link);
    if (ci === chapterIndex) {
      const list = element("div", undefined, "step-list");
      chapter.steps.forEach((step, si) => {
        const anchor = element("a", `${si + 1}. ${step.title}`, "step-link");
        anchor.href = address(chapter, si);
        if (si === stepIndex) anchor.setAttribute("aria-current", "step");
        list.append(anchor);
      });
      block.append(list);
    }
    get("chapters").append(block);
  });
}

function drawPath() {
  const chapter = data.chapters[chapterIndex];
  const active = chapter.steps[stepIndex].stage;
  const canvas = get("path");
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  const ratio = window.devicePixelRatio || 1;
  canvas.width = Math.round(width * ratio);
  canvas.height = Math.round(height * ratio);
  const ctx = canvas.getContext("2d");
  ctx.scale(ratio, ratio);
  const columns = width < 480 ? 2 : width < 800 ? 3 : chapter.flow.length;
  const rows = Math.ceil(chapter.flow.length / columns);
  const cellWidth = width / columns;
  const cellHeight = height / rows;
  const boxWidth = Math.min(150, cellWidth - 22);
  const boxHeight = 48;
  // 蛇形排布保持箭头顺序，窄屏无需横向拖动
  const points = chapter.flow.map((_, index) => {
    const row = Math.floor(index / columns);
    const col = row % 2 ? columns - 1 - index % columns : index % columns;
    return {x: cellWidth * (col + 0.5), y: cellHeight * (row + 0.5)};
  });
  for (let i = 0; i < points.length - 1; i++) {
    const start = points[i];
    const end = points[i + 1];
    const horizontal = start.y === end.y;
    const direction = horizontal ? Math.sign(end.x - start.x) : 1;
    const sx = start.x + (horizontal ? direction * boxWidth / 2 : 0);
    const sy = start.y + (horizontal ? 0 : boxHeight / 2);
    const ex = end.x - (horizontal ? direction * boxWidth / 2 : 0);
    const ey = end.y - (horizontal ? 0 : boxHeight / 2);
    ctx.strokeStyle = i < active ? "#087f75" : "#b7c4c7";
    ctx.lineWidth = 1.5;
    ctx.beginPath(); ctx.moveTo(sx, sy); ctx.lineTo(ex, ey); ctx.stroke();
    const angle = Math.atan2(ey - sy, ex - sx);
    ctx.beginPath(); ctx.moveTo(ex - 6 * Math.cos(angle - 0.5), ey - 6 * Math.sin(angle - 0.5));
    ctx.lineTo(ex, ey); ctx.lineTo(ex - 6 * Math.cos(angle + 0.5), ey - 6 * Math.sin(angle + 0.5)); ctx.stroke();
  }
  points.forEach((point, index) => {
    ctx.fillStyle = index === active ? "#087f75" : index < active ? "#e8f4f0" : "#f3f6f6";
    ctx.strokeStyle = index === active ? "#087f75" : "#d1dddd";
    ctx.beginPath(); ctx.roundRect(point.x - boxWidth / 2, point.y - boxHeight / 2, boxWidth, boxHeight, 5); ctx.fill(); ctx.stroke();
    ctx.fillStyle = index === active ? "#fff" : "#42545a";
    ctx.font = '13px "Microsoft YaHei",sans-serif'; ctx.textAlign = "center"; ctx.textBaseline = "middle";
    ctx.fillText(chapter.flow[index], point.x, point.y);
  });
  const description = `${chapter.flow.join(" → ")}；当前：${chapter.flow[active]}`;
  canvas.setAttribute("aria-label", description);
  get("path-text").textContent = description;
}

function render() {
  const chapter = data.chapters[chapterIndex];
  const step = chapter.steps[stepIndex];
  navigation();
  get("chapter-number").textContent = `CHAPTER ${chapter.id} / ${String(data.chapters.length).padStart(2, "0")}`;
  get("chapter-status").textContent = data.progress.confirmed_chapters.includes(chapter.id) ? "读者已确认" : "个人学习：未确认";
  get("chapter-title").textContent = chapter.title;
  get("question").textContent = chapter.question;
  get("example").textContent = chapter.example;
  get("step-count").textContent = `${stepIndex + 1} / ${chapter.steps.length}`;
  get("single-step").replaceChildren(stepBody(step, stepIndex));
  get("all-steps").replaceChildren(...chapter.steps.map(stepBody));
  get("single-step").hidden = continuous;
  get("all-steps").hidden = !continuous;
  get("mode-step").setAttribute("aria-pressed", String(!continuous));
  get("mode-all").setAttribute("aria-pressed", String(continuous));
  get("previous").disabled = stepIndex === 0;
  get("next").disabled = stepIndex === chapter.steps.length - 1;
  get("scope").textContent = chapter.scope;
  get("experiment-note").textContent = chapter.experiment.note;
  get("commands").textContent = chapter.experiment.commands;
  get("expected").textContent = chapter.experiment.expected;
  get("evidence-links").replaceChildren();
  chapter.experiment.links.forEach((ref) => {
    const anchor = element("a", ref.title); anchor.href = ref.href; get("evidence-links").append(anchor);
  });
  get("quiz").replaceChildren();
  chapter.quiz.forEach((item) => {
    const details = element("details"); details.append(element("summary", item.question), element("p", item.answer)); get("quiz").append(details);
  });
  get("next-chapter").replaceChildren();
  if (chapterIndex < data.chapters.length - 1) {
    const next = data.chapters[chapterIndex + 1]; const anchor = element("a", `下一章：${next.title}`); anchor.href = address(next, 0); get("next-chapter").append(anchor);
  } else get("next-chapter").textContent = "本轮材料到这里结束，学习停点以你的确认记录为准";
  document.title = `${chapter.title} · ${data.title}`;
  drawPath();
}

function fromHash() {
  const match = location.hash.match(/^#([0-9]+)-step-([0-9]+)$/);
  const candidate = match ? data.chapters.findIndex((c) => c.id === match[1]) : -1;
  chapterIndex = candidate >= 0 ? candidate : 0;
  stepIndex = candidate >= 0 ? Math.min(data.chapters[candidate].steps.length - 1, Math.max(0, Number(match[2]) - 1)) : 0;
  render();
  // 换步骤后回到正文起点，避免停留在上一节底部
  if (rendered) get("lesson").scrollIntoView({ block: "start" });
  else window.scrollTo(0, 0);
  rendered = true;
}

get("project-name").textContent = data.title;
get("confirmed-status").textContent = data.progress.confirmed_at ? `确认于 ${data.progress.confirmed_at}` : "尚未记录读者确认";
get("stop-note").textContent = data.progress.note;
const resume = data.progress.current || data.progress.suggested;
get("resume").href = `#${resume.chapter}-step-${resume.step}`;
get("resume").textContent = data.progress.current ? "回到确认停点" : "从建议起点开始";
get("previous").onclick = () => { if (stepIndex > 0) location.hash = address(data.chapters[chapterIndex], stepIndex - 1); };
get("next").onclick = () => { if (stepIndex + 1 < data.chapters[chapterIndex].steps.length) location.hash = address(data.chapters[chapterIndex], stepIndex + 1); };
get("mode-step").onclick = () => { continuous = false; render(); };
get("mode-all").onclick = () => { continuous = true; render(); };
window.addEventListener("hashchange", fromHash);
new ResizeObserver(drawPath).observe(get("path"));
if (window.lucide) window.lucide.createIcons();
fromHash();
