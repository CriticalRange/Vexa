"""Use Android DNS without replacing HTTPS/TLS or routing game traffic through a proxy."""
import ipaddress
import os
import socket

_original = socket.getaddrinfo


def configure():
    endpoint = os.environ.get('EPIC_DNS_BRIDGE')
    if not endpoint or getattr(socket.getaddrinfo, '_epic_bridge', False):
        return
    port, token = endpoint.split(':', 1)

    def resolve(host, service, family=0, type=0, proto=0, flags=0):
        if host is None or not isinstance(host, (str, bytes)):
            return _original(host, service, family, type, proto, flags)
        try:
            name = host.decode('utf-8') if isinstance(host, bytes) else host
        except UnicodeError as error:
            raise socket.gaierror(socket.EAI_NONAME, 'Invalid hostname') from error
        try:
            ipaddress.ip_address(name.split('%')[0])
            return _original(host, service, family, type, proto, flags)
        except ValueError:
            if flags & socket.AI_NUMERICHOST:
                return _original(host, service, family, type, proto, flags)
        try:
            name = name.encode('idna').decode('ascii')
        except UnicodeError as error:
            raise socket.gaierror(socket.EAI_NONAME, 'Invalid hostname') from error
        if not name or len(name) > 253 or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-' for c in name):
            raise socket.gaierror(socket.EAI_NONAME, 'Invalid hostname')
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as bridge:
                bridge.settimeout(15)
                bridge.connect(('127.0.0.1', int(port)))
                bridge.sendall((token + ' ' + name + '\n').encode())
                data = bytearray()
                while len(data) < 4096 and b'\n' not in data:
                    chunk = bridge.recv(1024)
                    if not chunk:
                        break
                    data.extend(chunk)
            raw_answers = data.decode('ascii').strip().split(',')
        except (OSError, UnicodeError) as error:
            raise socket.gaierror(socket.EAI_AGAIN, 'Android DNS lookup failed') from error
        answers = []
        for address in raw_answers:
            try:
                ipaddress.ip_address(address.split('%')[0])
            except ValueError:
                continue
            try:
                answers.extend(_original(address, service, family, type, proto, flags | socket.AI_NUMERICHOST))
            except socket.gaierror:
                continue
        if not answers:
            raise socket.gaierror(socket.EAI_NONAME, 'Android DNS lookup failed')
        # IPv4 first on VPNs such as gnirehtet that do not route IPv6.
        return sorted(answers, key=lambda answer: answer[0] != socket.AF_INET)

    resolve._epic_bridge = True
    socket.getaddrinfo = resolve
