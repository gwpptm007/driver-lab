#!/usr/bin/env python3
"""检查离线材料、输入样本，以及可选的仅注释改动边界。"""

import argparse
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from urllib.parse import unquote, urlsplit

sys.dont_write_bytecode = True
import build


def require(condition, message):
    if not condition:
        raise AssertionError(message)


class Links(HTMLParser):
    def __init__(self):
        super().__init__()
        self.links = []
        self.ids = set()

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        self.ids.add(attrs.get("id"))
        for key in ("href", "src"):
            if attrs.get(key):
                self.links.append(attrs[key])


def check_link(base, href):
    ref = urlsplit(href)
    if ref.scheme or not ref.path:
        return
    target = (base / unquote(ref.path)).resolve()
    require(target.is_file(), f"Broken link: {base} -> {href}")
    if ref.fragment and target.suffix == ".html" and not re.fullmatch(r"\d+-step-\d+", ref.fragment):
        parsed = Links()
        parsed.feed(target.read_text(encoding="utf-8"))
        require(ref.fragment in parsed.ids, f"Missing anchor: {href}")


def check_material():
    count = 0
    for name in build.NAMES:
        output = build.PROJECTS / name / "docs" / "learning"
        files, manifest = build.artifacts(name)
        for path, expected in files.items():
            require(path.read_text(encoding="utf-8") == expected, f"Stale generated file: {path}")
            if path.suffix == ".html":
                parser = Links()
                parser.feed(expected)
                for link in parser.links:
                    check_link(path.parent, link)
                    count += 1
        data = build.read_json(output / "chapters.json")
        for chapter in data["chapters"]:
            for link in chapter["experiment"]["links"]:
                check_link(output, link["href"])
                count += 1
        require(manifest["steps"] > 0, "Missing learning steps")
    # 只核对本轮维护入口，避免把全仓历史文档审核混进学习页测试
    docs = [build.PROJECTS / "README.md", build.PROJECTS / "LEARNING_GUIDE.md",
            build.HERE / "README.md", build.PROJECTS / "tests/TEST_RECORD_20261029_LEARNING.md"]
    for name in build.NAMES:
        project = build.PROJECTS / name
        docs += [project / "README.md", project / "docs/learning/README.md",
                 project / "docs/fundamentals/README.md"]
    for path in docs:
        for href in re.findall(r"\]\(([^)]+)\)", path.read_text(encoding="utf-8")):
            check_link(path.parent, href)
            count += 1
    print(f"LEARNING_LINKS_PASS references={count}")


def code_without_comments(text):
    # 先保留字符串和字符字面量，避免把其中的 // 或 /* 当成注释
    pattern = r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*'
    result = re.sub(pattern, lambda m: " " if m[0].startswith(("/*", "//")) else m[0], text)
    return [line.strip() for line in result.splitlines() if line.strip()]


def check_comments():
    output = subprocess.check_output(
        ["git", "-c", "core.safecrlf=false", "diff", "--name-only", "HEAD", "--", "linux-driver-lab/projects"], cwd=build.ROOT)
    files = [line for line in output.decode().splitlines() if Path(line).suffix in (".c", ".h")]
    for file in files:
        original = subprocess.check_output(["git", "show", f"HEAD:{file}"], cwd=build.ROOT).decode("utf-8")
        current = (build.ROOT / file).read_text(encoding="utf-8")
        require(code_without_comments(original) == code_without_comments(current), f"Code changed: {file}")
    print(f"LEARNING_COMMENTS_ONLY_PASS files={len(files)}")


def check_fixture():
    generator = build.PROJECTS / "project-dpdk-rdma-gateway/tools/gen_gateway_pcap.py"
    with tempfile.TemporaryDirectory(prefix="gateway-learning-") as directory:
        path = Path(directory) / "sample.pcap"
        subprocess.run([sys.executable, str(generator), str(path), "64"], check=True, capture_output=True)
        content = path.read_bytes()
    require(struct.unpack_from("<I", content)[0] == 0xA1B2C3D4, "Wrong PCAP magic")
    cursor = 24
    packets = []
    while cursor < len(content):
        require(cursor + 16 <= len(content), "Truncated PCAP record")
        _, _, size, original = struct.unpack_from("<IIII", content, cursor)
        cursor += 16
        require(size == original and cursor + size <= len(content), "Truncated packet")
        packets.append(content[cursor:cursor + size])
        cursor += size
    require(len(packets) == 64, "Expected 64 packets")
    udp = 0
    for index, packet in enumerate(packets):
        require(packet[12:14] == b"\x08\x00" and packet[14] == 0x45, "Wrong Ethernet/IP header")
        protocol = packet[23]
        if index % 4 == 3:
            require(protocol == 1, "Expected unsupported IP protocol")
            continue
        udp += 1
        require(protocol == 17, "Expected UDP")
        source, dest, length, _ = struct.unpack_from("!HHHH", packet, 34)
        require((source, dest, length) == (10000 + index, 20000, 40), "UDP example mismatch")
        expected = f"GATEWAY_UDP_{index:04d}".encode().ljust(32, b".")
        require(packet[42:] == expected, "Payload example mismatch")
    require(udp == 48, "Expected 48 UDP packets")
    print("LEARNING_PCAP_PASS packets=64 udp=48 unsupported=16 last_udp_index=62")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--comments-only", action="store_true")
    args = parser.parse_args()
    check_material()
    check_fixture()
    if args.comments_only:
        check_comments()
    print("LEARNING_VERIFY_PASS scope=materials_not_dataplane")


if __name__ == "__main__":
    main()
