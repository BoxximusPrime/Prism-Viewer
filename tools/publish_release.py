"""Publishes the installer built from HEAD as GitHub's latest release (doc/release.md).

    python tools/publish_release.py <major.minor.patch> [--dry-run]
    python tools/publish_release.py <major.minor.patch> --notes    (only puts the notes on a release already out)

The release's text is doc/release-notes/<version>.md with the install lines (INSTALL) under it.
Signs in with git's own stored GitHub login. The release stays a draft until its installer is uploaded, so the
viewer's update check never announces a version that cannot be downloaded yet. It never deletes or replaces a release or a file.
"""
import glob, json, os, re, ssl, subprocess, sys, urllib.error, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
API = "https://api.github.com/repos/BoxximusPrime/Prism-Viewer"
GIT_CERTIFICATES = "C:/Program Files/Git/mingw64/etc/ssl/certs/ca-bundle.crt"  # some Pythons here come without any
INSTALL = ("## Install\n\nWindows 10/11, 64-bit, DirectX 12 graphics card.\n\nRun the installer; it installs for your user only and "
           "needs no admin rights. It can make Prism open Second Life links (SLURLs).")


def git(*args, **kwargs):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True, **kwargs).stdout.strip()


def connect():
    login = git("credential", "fill", input="protocol=https\nhost=github.com\n\n")
    token = next(line.split("=", 1)[1] for line in login.splitlines() if line.startswith("password="))
    context = ssl.create_default_context()
    if os.path.exists(GIT_CERTIFICATES):
        context.load_verify_locations(GIT_CERTIFICATES)

    def call(method, url, data, kind="application/json"):
        request = urllib.request.Request(url, data=data, method=method, headers={
            "Authorization": "Bearer " + token, "Accept": "application/vnd.github+json", "Content-Type": kind})
        try:
            with urllib.request.urlopen(request, context=context) as reply:
                return json.load(reply)
        except urllib.error.HTTPError as error:
            sys.exit(f"{method} {url.split('?')[0]}: {error.code} {error.read().decode()[:400]}")

    return call


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1 or not re.fullmatch(r"\d+\.\d+\.\d+", args[0]):
        sys.exit(__doc__)
    version, tag = args[0], "v" + args[0]
    notes = os.path.join(ROOT, "doc", "release-notes", version + ".md")
    if not os.path.exists(notes):
        sys.exit(f"Write the patch notes first: {notes}")
    with open(notes, encoding="utf-8") as file:
        body = file.read().strip() + "\n\n" + INSTALL
    if "--notes" in sys.argv:
        call = connect()
        release = call("GET", f"{API}/releases/tags/{tag}", None)
        print("Updated", call("PATCH", f"{API}/releases/{release['id']}", json.dumps({"body": body}).encode())["html_url"])
        return
    if git("status", "--porcelain"):
        sys.exit("The tree has changes that are not committed.")
    head = git("rev-parse", "HEAD")
    if git("ls-remote", "origin", "refs/heads/main").split("\t")[0] != head:
        sys.exit("HEAD is not what origin/main has: push first.")
    if git("ls-remote", "--tags", "origin", "refs/tags/" + tag):
        sys.exit(f"{tag} exists already.")
    found = [p for p in glob.glob(os.path.join(ROOT, "build", "releases", f"Prism-{version}-*-Setup.exe"))
             if head.startswith(os.path.basename(p).split("-")[2]) and "modified" not in p]
    if len(found) != 1:
        sys.exit(f"Expected one installer for {version} at {head[:10]}, found {len(found)}.")
    asset = found[0]
    print(f"{tag} at {head[:10]}: {os.path.basename(asset)}, {os.path.getsize(asset)} bytes")
    if "--dry-run" in sys.argv:
        return

    call = connect()
    release = call("POST", API + "/releases", json.dumps({
        "tag_name": tag, "target_commitish": head, "name": "Prism " + version, "body": body, "draft": True}).encode())
    with open(asset, "rb") as file:
        uploaded = call("POST", release["upload_url"].split("{")[0] + "?name=" + os.path.basename(asset), file.read(),
                        "application/octet-stream")
    if uploaded["size"] != os.path.getsize(asset):
        sys.exit("The upload has the wrong size; the release is left as a draft.")
    release = call("PATCH", f"{API}/releases/{release['id']}", json.dumps({"draft": False, "make_latest": "true"}).encode())
    print("Published", release["html_url"])


main()
