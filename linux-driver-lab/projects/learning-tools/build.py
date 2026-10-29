#!/usr/bin/env python3
"""从章节数据和当前源码生成离线学习页，不修改个人进度。"""

import argparse
import hashlib
import html
import json
import os
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJECTS = HERE.parent
ROOT = PROJECTS.parent.parent
NAMES = ("project-dpdk-rdma-gateway", "project-network-acceleration-portfolio")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def relative(path, base):
    return os.path.relpath(path, base).replace("\\", "/")


def source_ref(ref, output, snapshots):
    path = (ROOT / ref["file"]).resolve()
    if not path.is_relative_to(ROOT) or not path.is_file():
        raise ValueError(f"Invalid source: {ref['file']}")
    content = path.read_text(encoding="utf-8")
    lines = content.splitlines()
    matches = [i for i, line in enumerate(lines) if ref["anchor"] in line]
    # 锚点必须唯一，避免源码变化后悄悄跳到错误位置
    if len(matches) != 1:
        raise ValueError(f"Anchor is not unique: {ref['file']} :: {ref['anchor']}")
    first = matches[0]
    last = min(len(lines), first + ref.get("lines", 18))
    name = hashlib.sha256(ref["file"].encode()).hexdigest()[:16] + ".html"
    snapshots[name] = (ref["file"], content)
    return dict(ref, line=first + 1, end_line=last,
                code="\n".join(lines[first:last]),
                href=f"sources/{name}#L{first + 1}")


def source_page(file, content, css):
    rows = "\n".join(
        f'<span class="source-line" id="L{i}"><a href="#L{i}">{i}</a>'
        f'<code>{html.escape(line)}</code></span>'
        for i, line in enumerate(content.splitlines(), 1))
    return f'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>{html.escape(file)} · 源码</title><link rel="stylesheet" href="{css}">
</head><body class="source-page"><header><a href="../index.html">返回学习页</a>
<h1>{html.escape(file)}</h1><p>当前源码快照 · SHA256 {hashlib.sha256(content.encode()).hexdigest()}</p></header>
<main><pre class="source-list">{rows}</pre></main></body></html>
'''


def artifacts(name):
    output = PROJECTS / name / "docs" / "learning"
    data = read_json(output / "chapters.json")
    progress = read_json(output / "progress.json")
    snapshots = {}
    ids = [chapter["id"] for chapter in data["chapters"]]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate chapter ID")
    for chapter in data["chapters"]:
        if not chapter["steps"] or not chapter["flow"]:
            raise ValueError(f"Empty chapter: {chapter['id']}")
        for step in chapter["steps"]:
            if not 0 <= step["stage"] < len(chapter["flow"]):
                raise ValueError(f"Invalid flow stage: {step['title']}")
            step["source"] = source_ref(step["source"], output, snapshots)
    for key in ("current", "suggested"):
        point = progress.get(key)
        if point is not None:
            chapter = next((c for c in data["chapters"] if c["id"] == point["chapter"]), None)
            if chapter is None or not 1 <= point["step"] <= len(chapter["steps"]):
                raise ValueError(f"Invalid progress pointer: {key}")
    if any(item not in ids for item in progress["confirmed_chapters"]):
        raise ValueError("Unknown confirmed chapter")
    data["progress"] = progress
    # 内嵌 JSON 避免 file:// 下 fetch 受限；转义防止源码意外结束 script
    payload = json.dumps(data, ensure_ascii=False).replace("<", "\\u003c")
    template = (HERE / "reader.html").read_text(encoding="utf-8")
    page = template.replace("__TITLE__", html.escape(data["title"]))
    page = page.replace("__ASSETS__", relative(HERE, output))
    page = page.replace("__DATA__", payload)
    result = {output / "index.html": page}
    for filename, (file, content) in snapshots.items():
        result[output / "sources" / filename] = source_page(
            file, content, relative(HERE / "reader.css", output / "sources"))
    manifest = {
        "sources": [{"file": file, "sha256": hashlib.sha256(content.encode()).hexdigest()}
                    for file, content in sorted(snapshots.values())],
        "chapters": len(data["chapters"]),
        "steps": sum(len(c["steps"]) for c in data["chapters"]),
        "progress_sha256": hashlib.sha256((output / "progress.json").read_bytes()).hexdigest(),
    }
    result[output / "manifest.json"] = json.dumps(manifest, ensure_ascii=False, indent=2) + "\n"
    return result, manifest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true", help="检查生成物是否与源码一致")
    args = parser.parse_args()
    # 先验证全部输入，再写文件，避免第二个项目配置出错时产生半套页面
    builds = [(name, *artifacts(name)) for name in NAMES]
    for name, files, manifest in builds:
        for path, content in files.items():
            if args.check:
                if not path.is_file() or path.read_text(encoding="utf-8") != content:
                    raise SystemExit(f"LEARNING_BUILD_STALE {path.relative_to(ROOT)}")
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content, encoding="utf-8", newline="\n")
        print(f"LEARNING_BUILD_PASS project={name} chapters={manifest['chapters']} "
              f"steps={manifest['steps']} sources={len(manifest['sources'])} check={args.check}")


if __name__ == "__main__":
    main()
