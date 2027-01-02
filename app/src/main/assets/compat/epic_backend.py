"""App-private Legendary adapter. This backend never launches a game/window.

Secrets travel in a private request file, never argv, stdout or diagnostics.
Game authentication is acquired right before a start and handed over in a file of its own.
"""
import hashlib
import json
import logging
import os
from pathlib import Path
import shutil
import subprocess
import sys


class UserError(ValueError):
    """Only explicitly authored messages may cross the backend UI boundary."""


def _shared_memory_child(name, queue):
    from multiprocessing.shared_memory import SharedMemory
    memory = SharedMemory(name=name)
    try:
        queue.put(memory.buf[0])
        memory.buf[0] = 41
    finally:
        memory.close()


def game_key(app):
    if not isinstance(app, str) or not app or len(app) > 256 or any(ord(c) < 32 for c in app):
        raise UserError('Invalid Epic app identifier')
    return 'epic-' + hashlib.sha256(app.encode()).hexdigest()[:32]


def inside(path, root):
    path, root = Path(path).resolve(), Path(root).resolve()
    if path == root or root not in path.parents:
        raise UserError('Game path must be inside the VEXA games folder')
    return path


def executable(install, root):
    directory = inside(install.install_path, root)
    path = inside(directory / install.executable.replace('\\', '/').lstrip('/'), directory)
    if not path.is_file():
        raise UserError('Installed Windows executable is missing')
    with path.open('rb') as stream:
        if stream.read(2) != b'MZ':
            raise UserError('Installed Windows executable is missing')
    return path


def init_core():
    # Avoid logging exceptions containing HTTP bodies, account data or auth codes.
    logging.disable(logging.CRITICAL)
    from epic_network import configure
    configure()
    from legendary.core import LegendaryCore
    core = LegendaryCore()
    return core


def account(core):
    user = core.lgd.userdata or {}
    return {'signedIn': bool(user), 'displayName': user.get('displayName', '')}


def library(core, root):
    games = core.get_game_list(update_assets=True, platform='Windows')
    result = []
    for game in games:
        if game.is_dlc:
            continue
        install = core.get_installed_game(game.app_name)
        path = None
        if install:
            try:
                path = executable(install, root)
            except ValueError:
                pass
        attrs = game.metadata.get('customAttributes', {})
        images = game.metadata.get('keyImages', [])
        result.append({'appName': game.app_name, 'id': game_key(game.app_name),
                       'title': game.app_title, 'installed': path is not None,
                       'executable': str(path) if path else '',
                       'installPath': install.install_path if install else '',
                       'needsVerification': bool(install and install.needs_verification),
                       'requiresLauncher': 'rockstar' in json.dumps(game.metadata).lower(),
                       'thirdPartyStore': game.third_party_store or '',
                       'image': next((i['url'] for i in images if i.get('type') == 'DieselGameBoxTall'), ''),
                       'offlineAllowed': attrs.get('CanRunOffline', {}).get('value', 'false') == 'true'})
    return {'games': sorted(result, key=lambda g: g['title'].casefold()), **account(core)}


def prerequisite_executable(app, game_root, relative, data):
    """Run allowlisted installers or the installed launcher in this game's prefix.

    This deliberately cannot select the game executable or fetch exchange auth.
    """
    allowed = {'Redistributables/Rockstar-Games-Launcher.exe',
               'Redistributables/Rockstar-Games-Epic.exe', 'installed-rockstar-launcher'}
    if relative not in allowed:
        raise UserError('Unsupported Epic prerequisite executable')
    core = init_core()
    try:
        install = core.get_installed_game(app)
        if not install:
            raise UserError('Import the Epic game before installing its prerequisites')
        executable(install, game_root)
        directory = inside(install.install_path, game_root)
        if directory != (Path(game_root).resolve() / game_key(app)):
            raise UserError('Epic prerequisite folder does not match the game identity')
        if relative == 'installed-rockstar-launcher':
            prerequisite = inside(data / 'pfx/drive_c/Program Files/Rockstar Games/Launcher/Launcher.exe', data)
        else:
            prerequisite = inside(directory / relative, directory)
        with prerequisite.open('rb') as stream:
            if stream.read(2) != b'MZ':
                raise UserError('Epic prerequisite executable is missing')
        return prerequisite
    finally:
        core.exit()


def launch_parameters(app, game_root, offline=False):
    """Called only when GameActivity starts the game."""
    core = init_core()
    try:
        if not core.lgd.userdata:  # core.login() raises without an account
            raise UserError('Sign in to Epic Games first, in Account > Epic Games.')
        if not offline and not core.login():
            # Legendary clears userdata for invalid credentials, but retains it
            # when HTTP/connection failures prevent validation or refresh.
            if core.lgd.userdata:
                raise UserError('Could not connect to Epic Games. Check the internet connection and try again; your account is still saved.')
            raise UserError('Epic sign-in expired. Sign in again in Account > Epic Games.')
        install = core.get_installed_game(app)
        if not install:
            raise UserError('Epic game is not imported or installed')
        executable(install, game_root)
        if offline and not install.can_run_offline:
            raise UserError('This game requires online authorization')
        if not offline and not core.is_noupdate_game(app) and not core.is_latest(app):
            raise UserError('Update this game from the Epic library before launching')
        return core.get_launch_parameters(app, offline=offline, disable_wine=True)
    finally:
        core.exit()


def prepare_launch(request):
    """Write what to start to request['launchFile']: folder, program and arguments, each ended by a NUL.

    The arguments contain Epic's one-time exchange code, so they go into no log, result or manifest.
    The runtime deletes the file when it reads it.
    """
    app, root = request['appName'], request['gamesRoot']
    data = Path(request['data']).resolve()
    if data.name != game_key(app):
        raise UserError('Prefix does not match the game identity')
    import rockstar_cef
    if app == rockstar_cef.APP_ID:
        rockstar_cef.prepare(data)
    if request.get('prerequisite'):
        program = prerequisite_executable(app, root, request['prerequisite'], data)
        folder, arguments = program.parent, []
    else:
        params = launch_parameters(app, root, offline=bool(request.get('offline')))
        program = Path(params.game_directory) / params.game_executable
        folder = params.working_directory
        arguments = params.game_parameters + params.user_parameters + params.egl_parameters
        if request.get('parent'):
            # Rockstar checks the launcher's parent process. This small
            # wrapper preserves Epic's genuine exchange-code arguments.
            parent = Path(params.game_directory) / 'EpicGamesLauncher.exe'
            if app != rockstar_cef.APP_ID or not parent.is_file():
                raise UserError('Epic parent helper is unavailable for this game')
            arguments = ['Z:' + str(program).replace('/', '\\'), *arguments]
            program = parent
    fields = [str(field) for field in (folder, program, *arguments)]
    if any('\0' in field for field in fields):
        raise UserError('Invalid Epic launch parameters')
    target = Path(request['launchFile'])
    with os.fdopen(os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as output:
        output.write(b''.join(field.encode() + b'\0' for field in fields))
    return {}


def execute(request):
    action = request['action']
    if action == 'launch':
        return prepare_launch(request)
    if action == 'check':
        from epic_network import configure
        configure()
        import ssl
        import requests
        from Cryptodome.Cipher import AES
        from multiprocessing import Queue, Process
        from multiprocessing.shared_memory import SharedMemory
        segment = SharedMemory(create=True, size=4096)
        queue = Queue()
        child = None
        try:
            segment.buf[0] = 37
            child = Process(target=_shared_memory_child, args=(segment.name, queue))
            child.start()
            assert queue.get(timeout=15) == 37
            child.join(timeout=15)
            assert child.exitcode == 0 and segment.buf[0] == 41
        finally:
            if child and child.is_alive():
                child.terminate()
                child.join(timeout=3)
            queue.close()
            queue.join_thread()
            segment.close()
            segment.unlink()
        AES.new(bytes(16), AES.MODE_ECB).encrypt(bytes(16))
        if request.get('network'):
            with requests.get('https://www.epicgames.com/', timeout=20) as response:
                if response.status_code >= 500:
                    raise UserError('Epic is temporarily unavailable')
        return {'version': '0.21.1', 'python': sys.version.split()[0], 'crypto': True,
                'sharedMemory': True, 'queue': True, 'tls': bool(request.get('network'))}
    config = Path(os.environ['LEGENDARY_CONFIG_PATH'])
    if action == 'logout':
        # Account state and cached owned metadata belong to this account only.
        if config.is_dir():
            shutil.rmtree(config)
        return {'signedIn': False, 'displayName': '', 'games': []}
    core = init_core()
    try:
        if action == 'status':
            return account(core)
        if action == 'auth':
            code = (request.get('code') or '').strip().strip('"')
            if code.startswith('{'):
                try:
                    payload = json.loads(code)
                except Exception as error:
                    raise UserError('Epic sign-in failed. Obtain a fresh authorization code and retry.') from error
                code = payload.get('authorizationCode', '') if isinstance(payload, dict) else ''
            code = code.strip() if isinstance(code, str) else ''
            if not code or not core.auth_code(code):
                raise UserError('Epic sign-in failed. Obtain a fresh authorization code and retry.')
            return account(core)
        if not core.lgd.userdata or not core.login():
            raise UserError('Sign in to Epic Games first')
        root = Path(request['gamesRoot']).resolve()
        root.mkdir(parents=True, exist_ok=True)
        if action == 'library':
            return library(core, root)
        app = request['appName']
        key = game_key(app)
        game = core.get_game(app, update_meta=True, platform='Windows')
        if not game or game.is_dlc:
            raise UserError('Owned Windows game metadata is unavailable')
        if action == 'import':
            path = inside(request['path'], root)
            if path != (root / key).resolve():
                raise UserError('Copy the game to the displayed VEXA game folder before importing')
            if not core.lgd.lock_installed():
                raise UserError('Another Epic installation is running')
            try:
                manifest, install = core.import_game(game, str(path), platform='Windows')
                executable(install, root)
                # Missing files must be repaired; never silently mark an arbitrary folder installed.
                missing = []
                for entry in manifest.file_manifest_list.elements:
                    candidate = inside(path / entry.filename.replace('\\', '/'), path)
                    if not candidate.is_file() or candidate.stat().st_size != entry.file_size:
                        missing.append(entry.filename)
                if missing:
                    raise UserError('Game files are incomplete. Copy all files before importing.')
                core.install_game(install)
                return library(core, root)
            finally:
                lock = getattr(getattr(core, 'lgd', None), '_installed_lock', None)
                if getattr(lock, 'is_locked', False):
                    lock.release()
        if action in ('install', 'repair'):
            # Close core before the CLI takes its installed-data lock.
            core.exit()
            command = [sys.executable, '-m', 'epic_cli', '-y', 'install', app,
                       '--base-path', str(root), '--game-folder', key, '--platform', 'Windows',
                       '--max-workers', '4', '--max-shared-memory', '256', '--skip-dlcs', '--skip-sdl']
            if action == 'repair':
                command += ['--repair']
            rc = subprocess.call(command, stdin=subprocess.DEVNULL,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            core = init_core()
            if not core.login():
                raise UserError('Files are kept. Sign in again to finish checking the installation.')
            install = core.get_installed_game(app)
            if rc != 0 or not install or install.needs_verification or not core.is_latest(app):
                raise UserError('Epic download did not finish. Retry to resume, or check connection and free storage.')
            executable(install, root)
            return library(core, root)
        raise UserError('Unsupported Epic action')
    finally:
        core.exit()


def main():
    os.umask(0o077)
    request_path, result_path = map(Path, sys.argv[1:3])
    # A private process group includes downloader workers and can be cancelled together.
    os.setsid()
    result_path.with_suffix('.pid').write_text(str(os.getpid()), encoding='utf-8')
    try:
        try:
            request = json.loads(request_path.read_text(encoding='utf-8'))
        finally:
            request_path.unlink(missing_ok=True)
        result = {'ok': True, 'data': execute(request)}
    except UserError as error:
        result = {'ok': False, 'message': str(error)}
    except Exception as error:
        result = {'ok': False, 'message': 'Epic operation failed (' + type(error).__name__ + '). Check connection and backend installation, then retry.'}
    temp = result_path.with_suffix('.tmp')
    temp.write_text(json.dumps(result), encoding='utf-8')
    os.chmod(temp, 0o600)
    temp.replace(result_path)


if __name__ == '__main__':
    main()
