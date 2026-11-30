#!/usr/bin/env python3
"""Install the ChatAI page into the pinned esp-wifi-connect component before compilation."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
UPSTREAM = ROOT / "xiaozhi-src"
SOURCE = ROOT / "firmware" / "board" / "chatai-tpios" / "web_admin.html"


def main() -> None:
    if not SOURCE.is_file():
        raise SystemExit(f"ChatAI Web Admin page not found: {SOURCE}")

    managed = UPSTREAM / "managed_components"
    candidates = []
    if managed.is_dir():
        for source in managed.glob("*/wifi_configuration_ap.cc"):
            manifest = source.parent / "idf_component.yml"
            if not manifest.is_file():
                continue
            metadata = manifest.read_text(encoding="utf-8")
            if "version: 3.3.3" in metadata and "78/esp-wifi-connect" in metadata:
                candidates.append(source)

    if len(candidates) != 1:
        raise SystemExit(
            "Expected exactly one managed 78/esp-wifi-connect v3.3.3 component; "
            f"found {len(candidates)}. No files were changed."
        )

    component = candidates[0].parent
    source_code = candidates[0].read_text(encoding="utf-8")
    required_routes = ('"/scan"', '"/submit"', '"/exit"')
    if "index_html_start" not in source_code or any(route not in source_code for route in required_routes):
        raise SystemExit(
            "The Wi-Fi component does not match the verified v3.3.3 portal layout. "
            "No files were changed."
        )

    destination = component / "assets" / "wifi_configuration.html"
    if not destination.is_file():
        raise SystemExit(f"Expected embedded portal asset not found: {destination}")

    shutil.copyfile(SOURCE, destination)
    print(f"Installed ChatAI Web Admin page into {component.name} (v3.3.3).")
    print("Wi-Fi provisioning handlers (/scan, /submit, /exit) remain unchanged.")

    # Gemini Live authenticates through a query parameter for this WebSocket
    # endpoint. The transport's debug log previously printed the complete path,
    # which would expose that credential when ESP logging is set to DEBUG.
    websocket_sources = []
    for source in managed.glob("*/src/web_socket.cc"):
        manifest = source.parent / "idf_component.yml"
        if manifest.is_file() and "78/esp-ml307" in manifest.read_text(encoding="utf-8"):
            websocket_sources.append(source)

    if len(websocket_sources) != 1:
        raise SystemExit(
            "Expected exactly one managed 78/esp-ml307 WebSocket source; "
            f"found {len(websocket_sources)}. No WebSocket log patch was applied."
        )

    websocket_source = websocket_sources[0]
    websocket_code = websocket_source.read_text(encoding="utf-8")
    old_log = '    ESP_LOGD(TAG, "Connecting to %s://%s:%s%s", protocol.c_str(), host.c_str(), port.c_str(), path.c_str());'
    new_log = (
        '    const size_t query_pos = path.find(\'?\');\\n'
        '    const std::string safe_path = query_pos == std::string::npos ? path : path.substr(0, query_pos) + "?[redacted]";\\n'
        '    ESP_LOGD(TAG, "Connecting to %s://%s:%s%s", protocol.c_str(), host.c_str(), port.c_str(), safe_path.c_str());'
    ).replace("\\n", "\n")
    if new_log not in websocket_code:
        if websocket_code.count(old_log) != 1:
            raise SystemExit(
                "The managed WebSocket logger no longer matches the verified "
                "source anchor. No WebSocket log patch was applied."
            )
        websocket_code = websocket_code.replace(old_log, new_log, 1)
        websocket_source.write_text(websocket_code, encoding="utf-8")
    print(f"Redacted WebSocket query strings in {websocket_source.parent.name} debug logs.")


if __name__ == "__main__":
    main()
