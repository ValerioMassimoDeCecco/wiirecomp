#!/usr/bin/env python3
"""Render anywii-tracking.json as TRACKING.md.

The generated file is deterministic: the date comes from project.analyzed_at,
never from the current clock, and the same JSON always produces the same bytes.

Usage:
    python tools/tracking_to_md.py [input.json] [output.md]
"""

from __future__ import annotations

import json
import re
import sys
from collections import Counter
from pathlib import Path

ALLOWED_STATUSES = ("done", "wip", "todo")
DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
PROGRESS_WIDTH = 24


class TrackingError(Exception):
    pass


def fail(message: str) -> None:
    print(f"tracking_to_md: {message}", file=sys.stderr)
    raise SystemExit(1)


def load_tracking(path: Path) -> dict:
    try:
        with path.open("r", encoding="utf-8") as handle:
            data = json.load(handle)
    except json.JSONDecodeError as exc:
        fail(f"invalid JSON in {path}: {exc}")
    except OSError as exc:
        fail(f"cannot read {path}: {exc}")

    if not isinstance(data, dict):
        fail("tracking root must be a JSON object")
    if not isinstance(data.get("items"), list):
        fail("tracking.items must be a list")
    if not isinstance(data.get("extra_items"), list):
        fail("tracking.extra_items must be a list")

    project = data.get("project")
    if not isinstance(project, dict):
        fail("tracking.project must be an object")
    analyzed_at = project.get("analyzed_at")
    if not isinstance(analyzed_at, str) or not DATE_RE.match(analyzed_at):
        fail("project.analyzed_at must be a YYYY-MM-DD date")

    summary = data.get("summary")
    if not isinstance(summary, dict):
        fail("tracking.summary must be an object")

    items = data["items"] + data["extra_items"]
    for item in items:
        validate_item(item)

    counts = Counter(item["status"] for item in items)
    expected = {
        "total": len(items),
        "done": counts["done"],
        "wip": counts["wip"],
        "todo": counts["todo"],
    }
    for key, value in expected.items():
        if summary.get(key) != value:
            fail(f"summary mismatch for {key}: JSON says {summary.get(key)!r}, data says {value}")

    return data


def validate_item(item: object) -> None:
    if not isinstance(item, dict):
        fail("every item must be a JSON object")
    item_id = item.get("id")
    if not isinstance(item_id, str) or not item_id:
        fail("every item needs a non-empty string id")

    status = item.get("status")
    if status not in ALLOWED_STATUSES:
        fail(f"{item_id}: invalid status {status!r} (allowed: {', '.join(ALLOWED_STATUSES)})")

    for field in ("category", "name", "description"):
        if not isinstance(item.get(field), str):
            fail(f"{item_id}: {field} must be a string")
    if not isinstance(item.get("notes"), str):
        fail(f"{item_id}: notes must be a string")

    evidence = item.get("evidence")
    if not isinstance(evidence, list) or not all(isinstance(entry, str) for entry in evidence):
        fail(f"{item_id}: evidence must be a list of strings")
    if status != "todo" and not any(entry.strip() for entry in evidence):
        fail(f"{item_id}: status is {status!r} but evidence is empty")


def escape_cell(text: str) -> str:
    text = text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    text = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "<br>")
    return text.replace("|", "\\|")


def code_span(text: str) -> str:
    text = escape_cell(text)
    if "`" in text:
        return f"`` {text} ``"
    return f"`{text}`"


def table_for(items: list[dict]) -> list[str]:
    lines = [
        "| Status | Name | Description | Notes | Evidence |",
        "| --- | --- | --- | --- | --- |",
    ]
    for item in items:
        name = f"`{item['id']}` {escape_cell(item['name'])}"
        description = escape_cell(item['description'])
        notes = escape_cell(item['notes'])
        evidence = "<br>".join(code_span(entry) for entry in item['evidence'])
        lines.append(
            f"| `{item['status']}` | {name} | {description} | {notes} | {evidence} |"
        )
    return lines


def grouped_by_category(items: list[dict]) -> list[tuple[str, list[dict]]]:
    order: list[str] = []
    groups: dict[str, list[dict]] = {}
    for item in sorted(items, key=lambda entry: entry["id"]):
        category = item["category"]
        if category not in groups:
            groups[category] = []
            order.append(category)
        groups[category].append(item)
    return [(category, groups[category]) for category in order]


def render(data: dict) -> str:
    summary = data["summary"]
    total = summary["total"]
    done = summary["done"]
    percent = 0 if total == 0 else (done * 100 + total // 2) // total
    filled = 0 if total == 0 else (done * PROGRESS_WIDTH + total // 2) // total
    bar = "#" * filled + "-" * (PROGRESS_WIDTH - filled)

    lines = [
        "# AnyWii Tracking",
        "",
        f"**Analyzed:** {data['project']['analyzed_at']}",
        "",
        f"**Summary:** {total} total, {done} done, {summary['wip']} wip, {summary['todo']} todo",
        "",
        f"**Progress:** `[{bar}]` {percent}%",
        "",
        "> Copertura della checklist hardware/software: non è una percentuale di giochi funzionanti",
        "> né una stima di completezza del porting. Vedi \"Limiti noti\" nel README.",
        "",
    ]

    for category, items in grouped_by_category(data["items"]):
        lines.append(f"## {category}")
        lines.append("")
        lines.extend(table_for(items))
        lines.append("")

    lines.append("## Extra items")
    lines.append("")
    extra_groups = grouped_by_category(data["extra_items"])
    if not extra_groups:
        lines.append("_None._")
        lines.append("")
    else:
        for category, items in extra_groups:
            lines.append(f"### {category}")
            lines.append("")
            lines.extend(table_for(items))
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def main(argv: list[str]) -> int:
    repo_root = Path(__file__).resolve().parent.parent
    input_path = Path(argv[1]) if len(argv) > 1 else repo_root / "anywii-tracking.json"
    output_path = Path(argv[2]) if len(argv) > 2 else repo_root / "TRACKING.md"

    data = load_tracking(input_path)
    output = render(data)
    try:
        output_path.write_text(output, encoding="utf-8", newline="\n")
    except OSError as exc:
        fail(f"cannot write {output_path}: {exc}")

    print(f"tracking_to_md: wrote {output_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
