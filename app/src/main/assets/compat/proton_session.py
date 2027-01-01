#!/usr/bin/env python3
"""Run upstream Proton unchanged and retain the session until wineserver exits.

Executed by guest Linux Python under FEX, never by Android's host interpreter.
The native supervisor owns cancellation of the complete tagged process tree.
"""
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def join_steam_client(ipc, timeout=90):
    """Let the game find VEXA's running Steam client, and wait until it is signed in."""
    home = Path(os.environ["HOME"]) / ".steam"
    home.mkdir(parents=True, exist_ok=True)
    for name in ("steam.pid", "steam.token", "steam.pipe", "registry.vdf", "root", "steam"):
        link = home / name
        if link.is_symlink() or link.is_file():
            link.unlink()
        if not link.exists():
            link.symlink_to(Path(os.environ["VEXA_STEAM_HOME"]) / ".steam" / name)
    ready = Path(ipc) / "ready"
    end = time.monotonic() + timeout
    while not ready.exists():
        if (Path(ipc) / "failed").exists() or time.monotonic() > end:
            return False
        time.sleep(0.2)
    return True


def main():
    if len(sys.argv) < 3:
        raise RuntimeError("usage: proton_session.py PROTON_DIRECTORY GAME [ARG ...]")
    proton = Path(sys.argv[1]).resolve()
    game = sys.argv[2]
    data = Path(os.environ["STEAM_COMPAT_DATA_PATH"]).resolve()
    # This is deliberately outside pfx: Proton owns and may migrate that tree.
    data.mkdir(parents=True, exist_ok=True)
    with (data / ".vexa-session.lock").open("a+") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("VEXA: this game's Proton session is already running", file=sys.stderr)
            return 75
        result_path = (Path(os.environ["VEXA_ARTIFACTS"]) / "proton-session.json").resolve()
        result_path.parent.mkdir(parents=True, exist_ok=True)

        def record(state, **fields):
            value = {"state": state, "pid": os.getpid(), "time": time.time(), **fields}
            temporary = result_path.with_suffix(".json.tmp")
            temporary.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
            os.replace(temporary, result_path)

        # No shell splitting: spaces, empty arguments and metacharacters survive.
        record("starting")
        started = time.monotonic()
        arguments = sys.argv[3:]
        if epic_app := os.environ.get("VEXA_EPIC_APP"):
            from rockstar_cef import APP_ID as ROCKSTAR_APP_ID
            if epic_app == ROCKSTAR_APP_ID:
                from rockstar_cef import prepare
                cef = prepare(data)
                report = result_path.parent / "rockstar-cef-compat.json"
                temporary = report.with_suffix(".json.tmp")
                temporary.write_text(json.dumps(cef, indent=2) + "\n", encoding="utf-8")
                os.replace(temporary, report)
            if prerequisite := os.environ.get("VEXA_EPIC_PREREQUISITE"):
                from epic_backend import prerequisite_executable
                game = str(prerequisite_executable(epic_app, os.environ["VEXA_EPIC_GAMES_ROOT"], prerequisite))
                os.chdir(Path(game).parent)
            else:
                from epic_backend import launch_parameters
                params = launch_parameters(epic_app, os.environ["VEXA_EPIC_GAMES_ROOT"],
                                           offline=os.environ.get("VEXA_EPIC_OFFLINE") == "1")
                # Auth is acquired here, after the Android manifest/logging boundary.
                # Metadata may select a launcher; preserve it and its exact arguments.
                game = str(Path(params.game_directory) / params.game_executable)
                arguments = params.game_parameters + params.user_parameters + params.egl_parameters + arguments
                os.chdir(params.working_directory)
                os.environ.update(params.environment)
                if os.environ.get("VEXA_EPIC_PARENT") == "1":
                    # Rockstar checks the launcher's parent process. This small
                    # wrapper preserves Epic's genuine exchange-code arguments.
                    parent = Path(params.game_directory) / "EpicGamesLauncher.exe"
                    if epic_app != "9d2d0eb64d5c44529cece33fe2a46482" or not parent.is_file():
                        raise RuntimeError("Epic parent helper is unavailable for this game")
                    arguments = ["Z:" + game.replace("/", "\\"), *arguments]
                    game = str(parent)
            os.environ["PROTON_LOG"] = "0"
            # Installer diagnostics never acquire Epic exchange credentials.
            # Keep normal game launch logging disabled at the auth boundary.
            os.environ["WINEDEBUG"] = (
                "-all,err+all,+loaddll,+process" if prerequisite and
                os.environ.get("VEXA_EPIC_INSTALLER_TRACE") == "1" else "-all"
            )
        if ipc := os.environ.get("VEXA_STEAM_IPC"):
            record("waiting-for-steam")
            if not join_steam_client(ipc):
                print("VEXA: the Steam client is not available", file=sys.stderr)
                record("exited", exit_code=76)
                return 76
        rc = subprocess.call([sys.executable, str(proton / "proton"), "run", game, *arguments])
        record("waiting-for-wineserver", proton_exit=rc)
        # waitforexitandrun waits BEFORE launching. Explicitly waiting AFTER the
        # official launcher exits keeps forked game/helper processes in-session.
        wait_env = os.environ.copy()
        wait_env["WINEPREFIX"] = str(data / "pfx")
        wait_env["LD_LIBRARY_PATH"] = ":".join(filter(None, (
            str(proton / "files/lib64"), str(proton / "files/lib"),
            wait_env.get("LD_LIBRARY_PATH", ""),
        )))
        waited = subprocess.call([str(proton / "files/bin/wineserver"), "-w"], env=wait_env)
        exit_code = rc if rc else waited
        if exit_code < 0:
            exit_code = 128 - exit_code
        record("exited", proton_exit=rc, wineserver_exit=waited,
               exit_code=exit_code, seconds=round(time.monotonic() - started, 3))
        return exit_code


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:
        print(f"VEXA Proton session: {type(error).__name__}: {error}", file=sys.stderr)
        sys.exit(70)
