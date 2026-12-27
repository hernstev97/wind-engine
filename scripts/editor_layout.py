"""Recompute clipping from saved Dear ImGui geometry without running the editor."""

import json
import math

from setup_deps import require


def rectangle(box):
    require(isinstance(box, list) and len(box) == 4 and
            all(type(n) in (float, int) and math.isfinite(n) for n in box) and
            box[0] < box[2] and box[1] < box[3], f"invalid rectangle {box}")
    return box


def inside(box, edge):
    return edge[0] <= box[0] and edge[1] <= box[1] and box[2] <= edge[2] and box[3] <= edge[3]


def identifier(item, text=False):
    key, label = item["id"], item["label"]
    require(type(key) is int and (key == 0 if text else 0 < key < 2**32) and
            isinstance(label, str) and label, "missing ImGui identifier or label")
    return key


def inspect_layout(path):
    data = json.loads(path.read_text())
    width, height, frames = data["width"], data["height"], data["frames"]
    require(data["schema"] == 1 and type(width) is type(height) is int and
            height in (540, 720, 1080) and width == height * 16 // 9 and
            isinstance(frames, list) and frames, "invalid or empty layout")
    screen = [0, 0, width, height]
    total = items = 0
    examples = []
    for index, frame in enumerate(frames):
        require(frame["frame"] == index and isinstance(frame["panels"], list) and frame["panels"],
                "missing layout frame or panel")
        unique = set()
        clipped = 0
        for panel in frame["panels"]:
            panel_id = identifier(panel)
            box, clip = rectangle(panel["rect"]), rectangle(panel["clip_rect"])
            require(panel_id not in unique and inside(box, screen) and inside(clip, box) and
                    isinstance(panel["widgets"], list) and panel["widgets"], "invalid or duplicate panel")
            unique.add(panel_id)
            for widget in panel["widgets"]:
                kind = widget["type"]
                require(kind in ("tile", "checkbox", "button", "slider", "text"), "unknown control")
                key = identifier(widget, text=kind == "text")
                require(not key or key not in unique, "duplicate ImGui ID")
                unique.add(key)
                bounds = rectangle(widget["rect"])
                cut = not inside(bounds, clip)
                if kind == "slider":
                    # The slider uses an empty value format. Its caption is a separate text item.
                    require(widget["text_rect"] is None, "unexpected slider text")
                else:
                    text = rectangle(widget["text_rect"])
                    cut |= not inside(text, clip) or (kind in ("button", "tile") and not inside(text, bounds))
                require(widget["clipped"] is cut, f"incorrect clipping flag for {widget['label']}")
                items += 1
                if cut:
                    clipped += 1
                    if len(examples) < 10:
                        examples.append({"frame": index, "panel": panel["label"], "label": widget["label"],
                                         "id": key, "rect": bounds, "text_rect": widget["text_rect"],
                                         "clip_rect": clip})
        require(frame["clipped"] == clipped, "stale frame clipping count")
        total += clipped
    require(data["clipped"] == total and data["status"] == ("FAIL" if total else "PASS"),
            "stale layout result")
    return {"frames": len(frames), "width": width, "height": height, "widgets": items,
            "clipped": total, "examples": examples}


def verify_traces(root, commands):
    """Match saved live editor reports to their input, layout and optional video sample clocks."""
    sessions = [c for c in commands if "inputs" in c and "--headless" in c["command"]]
    reports = list(root.glob("**/native/report.json"))
    outputs = {c["command"][c["command"].index("--out")+1]: c["inputs"]
               for c in sessions if c["exit"] == 0}
    require(len(sessions) == len(reports) == len(outputs), "missing or extra native trace")
    for path in reports:
        folder = path.parent
        live = json.loads(path.read_text())
        require(live["output"] in outputs and live == json.loads((folder.parent/"editor.json").read_text()) and
                live["render_target"] == "offscreen" and live["exit_code"] == 0,
                f"stale native run {folder}")
        inputs = outputs.pop(live["output"])
        summary = inspect_layout(folder/"layout.json")
        require(summary["frames"] == live["editor_frames"] and not summary["clipped"] and
                (summary["width"], summary["height"]) == (live["width"], live["height"]),
                "inconsistent frame or clipping count")
        previous = step = 0
        with (folder/"events.jsonl").open() as events:
            for line in events:
                row = json.loads(line)
                require(0 <= row["frame"] < summary["frames"] and row["world_hash"],
                        "missing frame or draft in event log")
                if row["event"] == "ipc":
                    require(row["action"] in ("apply", "reject") and row["widget"] == "ipc",
                            "unidentified IPC transaction")
                    continue
                require(step < len(inputs) and row["input"] == inputs[step]["sent"] and
                        row["step"] == step and previous < row["action_frame"] <= row["frame"] and
                        row["event"] == row["input"]["event"] and row["code"] == "OK" and
                        row["action"] and row["action"] != "miss", "stale or missed editor input")
                step += 1
                previous = row["frame"]
        require(step == live["script_steps"] == len(inputs), "incomplete event log")
        receipt = folder.parent/"receipt.json"
        if receipt.is_file():
            samples = json.loads(receipt.read_text())["samples"]
            numbers = [s["editor_frame"] for s in samples]
            require(numbers and all(type(n) is int for n in numbers) and numbers == sorted(numbers) and
                    0 <= numbers[0] < numbers[-1] < summary["frames"], "invalid sampled editor frames")
