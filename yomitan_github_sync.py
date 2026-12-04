#!/usr/bin/env python3
"""Unified single-script GitHub sync & Permanent Release controller for YomiTanDesktop."""
import argparse
import json
import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"
DEFAULT_TOKEN_FILE = "github_token.json"


def load_cfg(token_file: str) -> dict:
    if not os.path.isfile(token_file):
        raise SystemExit(f"Token config not found: {token_file}")
    with open(token_file, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    if not cfg.get("repo") or not cfg.get("token"):
        raise SystemExit("Token JSON must contain 'repo' and 'token'.")
    cfg.setdefault("branch", "master")
    return cfg


def gh_api(cfg: dict, path: str, method: str = "GET", payload: dict | None = None) -> dict:
    url = f"https://api.github.com/repos/{cfg['repo']}{path}"
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {
        "Authorization": f"Bearer {cfg['token']}",
        "Accept": "application/vnd.github+json",
        "User-Agent": UA,
    }
    if data is not None:
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=30) as resp:
        raw = resp.read().decode("utf-8")
        return json.loads(raw) if raw else {}


def read_version(root: str) -> str:
    vf = os.path.join(root, "VERSION")
    if os.path.isfile(vf):
        return open(vf, "r", encoding="utf-8").read().strip()
    return "1.0.0"


def run(cmd: list[str], cwd: str) -> None:
    subprocess.run(cmd, cwd=cwd, check=True)


def cmd_init(args):
    cfg = load_cfg(args.token_file)
    root = os.path.abspath(args.repo_dir)
    if not os.path.isdir(os.path.join(root, ".git")):
        run(["git", "init", "-b", cfg["branch"]], root)
    remote_url = f"https://x-access-token:{cfg['token']}@github.com/{cfg['repo']}.git"
    existing = subprocess.run(["git", "remote"], cwd=root, capture_output=True, text=True).stdout.split()
    if "origin" in existing:
        run(["git", "remote", "set-url", "origin", remote_url], root)
    else:
        run(["git", "remote", "add", "origin", remote_url], root)
    print(f"Initialized git remote for {cfg['repo']} ({cfg['branch']}).")


def cmd_publish(args):
    cfg = load_cfg(args.token_file)
    root = os.path.abspath(args.repo_dir)
    ver = args.version or read_version(root)
    tag = f"v{ver.lstrip('v')}"
    run(["git", "add", "-A"], root)
    st = subprocess.run(["git", "status", "--porcelain"], cwd=root, capture_output=True, text=True).stdout.strip()
    if st:
        run(["git", "commit", "-m", args.message or f"Release {tag}"], root)
    run(["git", "push", "-u", "origin", cfg["branch"]], root)
    run(["git", "tag", "-f", tag], root)
    run(["git", "push", "-f", "origin", tag], root)
    print(f"Published {cfg['repo']} @ {tag} (CI & Permanent Release triggered).")


def cmd_status(args):
    cfg = load_cfg(args.token_file)
    runs = gh_api(cfg, "/actions/runs?per_page=5").get("workflow_runs", [])
    print(f"Repository: {cfg['repo']}")
    for r in runs:
        print(f"  Run #{r.get('run_number')} | {r.get('name')} | {r.get('status')} / {r.get('conclusion')} | {r.get('html_url')}")
    try:
        rel = gh_api(cfg, "/releases/latest")
        print(f"Latest Release: {rel.get('tag_name')} -> {rel.get('html_url')}")
    except Exception:
        print("Latest Release: (none yet)")


def cmd_pull_release(args):
    cfg = load_cfg(args.token_file)
    rel = gh_api(cfg, "/releases/latest")
    assets = rel.get("assets", [])
    target = next((a for a in assets if a["name"].endswith("_Win64.zip")), None)
    if not target:
        raise SystemExit("No Win64 release zip found in latest release.")
    os.makedirs(args.dest, exist_ok=True)
    zpath = os.path.join(args.dest, target["name"])
    req = urllib.request.Request(target["browser_download_url"], headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=180) as r, open(zpath, "wb") as out:
        shutil.copyfileobj(r, out, 1024 * 1024)
    print(f"Downloaded {target['name']} ({os.path.getsize(zpath):,} bytes) to {zpath}")
    if args.extract:
        with zipfile.ZipFile(zpath, "r") as zf:
            for member in zf.namelist():
                base = os.path.basename(member)
                if base in {"desktop_prefs.json", "github_token.json", "token.json", "vault_config.json", "rclone.conf"}:
                    continue
                zf.extract(member, args.dest)
        print(f"Extracted safely to {args.dest} (local user config preserved).")


def main():
    p = argparse.ArgumentParser(description="YomiTanDesktop GitHub Sync & Release Controller")
    p.add_argument("--token-file", default=DEFAULT_TOKEN_FILE)
    p.add_argument("--repo-dir", default=".")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("init")
    pub = sub.add_parser("publish")
    pub.add_argument("--version", default="")
    pub.add_argument("--message", default="")
    sub.add_parser("status")
    pr = sub.add_parser("pull-release")
    pr.add_argument("--dest", default="YomiTanDesktop_Latest")
    pr.add_argument("--extract", action="store_true")
    args = p.parse_args()
    {"init": cmd_init, "publish": cmd_publish, "status": cmd_status, "pull-release": cmd_pull_release}[args.cmd](args)


if __name__ == "__main__":
    main()
