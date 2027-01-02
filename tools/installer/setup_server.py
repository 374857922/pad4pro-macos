# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The main process of the installer on the tablet. It starts the touch interface, drives it with one JSON
message a line (the interface holds every text; this side sends identifiers and numbers), joins Wi-Fi with erhai-net and
runs the transaction chosen (tablet.TabletInstaller). The log is kept in memory and copied to
EFI/erhai-installer/install.log once the ESP can be written. An HTTP proxy typed on the Wi-Fi screen carries
every request of the session."""
import contextlib
import io
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import threading
import time
import traceback
import urllib.parse
import urllib.request

import tablet
from layout import GIB, LAYOUT_SYSTEMS, LAYOUTS, LEAST_GIB, give_to_macos, need, plan, shares
import seed_settings  # in image/, which main puts on the path

RELEASE = Path('/opt/erhai/release.json')
UI = '/bin/erhai-installer-ui'
# Init returns the tablet to fastboot after a while without a mark: each user action and progress update makes one.
MARK = '/bin/installer-mark'
# installer-server leaves this once a computer has run a command in this session.
HOST = '/run/installer-host'
STEPS = {
    'install': ('check', 'partition', 'download', 'assemble', 'boot'),
    'reinstall-macos': ('check', 'partition', 'download', 'assemble', 'boot'),
    'update': ('check', 'download', 'boot'),
    'new-macos': ('check', 'download', 'assemble', 'boot'),   # an update whose macOS is not the installed one
    'update-installer': ('check', 'download', 'boot'),
    'restore-android': ('check', 'boot', 'partition'),
    'resize': ('check', 'partition'),
}
# Nominal sizes and rates until the steps report their own: the progress bar weighs each step by its bytes.
NOMINAL_BYTES = dict(check=64 << 20, partition=1 << 30, download=13 * GIB, assemble=24 * GIB, boot=256 << 20)
INSTALLER_DOWNLOAD_BYTES = 96 << 20   # installer.img, sealed to boot_a's size
WRITE_RATE = 300e6
DOWNLOAD_RATE = 20e6
# On the tablet the assembly's 24 GiB take 11 minutes.
ASSEMBLE_RATE = 40e6
# A 25 KB/s link (#428) delivers one of _get's 256 KiB reads in about 10 s: a shorter window reads 0 between them.
RATE_WINDOW = 10
# Under 2 s a step's span is mostly its first request's setup (name, TCP, TLS, then again after the redirect).
RATE_MIN_SPAN = 2
REBOOT_SECONDS = 10
# host:port, the host a name, an IPv4 address or a bracketed IPv6 one.
PROXY = re.compile(r'(?:http://)?([A-Za-z0-9.-]+|\[[0-9A-Fa-f:.]+\]):([0-9]{1,5})')
# Linux sends a SYN at 0, 1 and 3 s (initial RTO 1 s, RFC 6298 2.1, doubled each time): three tries.
PROXY_TIMEOUT = 5
_UNSET = object()


def validate_ssid(ssid):
    if not isinstance(ssid, str) or not ssid or len(ssid.encode('utf-8')) > 32:
        return False
    return not any(ord(ch) < 32 or ord(ch) == 127 for ch in ssid)


def validate_ip_params(ip_mode, ip='', gateway='', dns=''):
    """Validate and normalize IPv4 mode/address/gateway/DNS parameters. Returns (ip_cidr, gw, dns_csv) or None."""
    if ip_mode not in ('dhcp', 'static'):
        return None
    ip = (ip or '').strip()
    gateway = (gateway or '').strip()
    dns = (dns or '').strip()
    try:
        iface = None
        if ip_mode == 'static':
            if not ip:
                return None
            raw = ip if '/' in ip else f'{ip}/24'
            iface = ipaddress.IPv4Interface(raw)
            if iface.network.prefixlen < 1 or iface.network.prefixlen > 32:
                return None
            if iface.ip.is_unspecified or iface.ip.is_loopback or iface.ip.is_multicast:
                return None
            if iface.network.prefixlen <= 30 and iface.ip in (iface.network.network_address, iface.network.broadcast_address):
                return None
        gw = None
        if gateway:
            gw = ipaddress.IPv4Address(gateway)
            if gw.is_unspecified or gw.is_loopback or gw.is_multicast:
                return None
            if iface is not None:
                if gw not in iface.network or gw == iface.ip:
                    return None
                if iface.network.prefixlen <= 30 and gw in (iface.network.network_address, iface.network.broadcast_address):
                    return None
        dns_list = []
        if dns:
            for part in re.split(r'[\s,]+', dns):
                if not part:
                    continue
                addr = ipaddress.IPv4Address(part)
                if addr.is_unspecified or addr.is_loopback or addr.is_multicast:
                    return None
                text = str(addr)
                if text not in dns_list:
                    dns_list.append(text)
            if len(dns_list) > 3:
                return None
    except ValueError:
        return None
    return (str(iface) if iface is not None else '', str(gw) if gw is not None else '', ','.join(dns_list))


class Log(io.TextIOBase):
    """Everything the transactions print, kept in memory."""

    def __init__(self):
        self.lines = []
        self.lock = threading.Lock()

    def write(self, text):
        with self.lock:
            self.lines.append(text)
        return len(text)

    def text(self):
        with self.lock:
            return ''.join(self.lines)


def nominal_rate(name):
    return dict(download=DOWNLOAD_RATE, assemble=ASSEMBLE_RATE).get(name, WRITE_RATE)


class Progress:
    """Step states, byte counts and the remaining time of one transaction."""

    def __init__(self, steps, totals):
        self.steps = list(steps)
        self.state = {name: 'pending' for name in self.steps}
        self.done = {name: 0 for name in self.steps}
        self.total = {name: totals.get(name, NOMINAL_BYTES.get(name, 1 << 20)) for name in self.steps}
        self.started = {}
        self.samples = {}
        self.shown = 0

    def activate(self, name):
        if name not in self.state:
            return
        index = self.steps.index(name)
        for earlier in self.steps[:index]:
            if self.state[earlier] != 'done':
                self.state[earlier] = 'done'
                self.done[earlier] = self.total[earlier]
        self.state[name] = 'active'
        if name not in self.started:
            self.started[name] = (time.monotonic(), self.done[name])
            self.samples[name] = [self.started[name]]

    def update(self, name, done, total):
        if name not in self.state:
            return
        if self.state[name] == 'pending':
            self.activate(name)
        if total:
            self.total[name] = total
        self.done[name] = min(done, self.total[name])
        now = time.monotonic()
        samples = self.samples[name]
        samples.append((now, self.done[name]))
        # The first sample kept is the count at the start of any window rate() can still ask for.
        while len(samples) > 1 and samples[1][0] <= now - RATE_WINDOW:
            samples.pop(0)

    def finish(self):
        for name in self.steps:
            self.state[name] = 'done'
            self.done[name] = self.total[name]

    def rate(self, name):
        """Bytes a second of a running step. The download's over the last RATE_WINDOW seconds up to now (or since it
        began), so a stall or a slower network shows at once. The local steps report in a few coarse stages, minutes
        apart: their average since they began, the nominal rate until they first move."""
        if name not in self.started:
            return None
        now = time.monotonic()
        began, at_start = self.started[name]
        elapsed = now - began
        if name != 'download':
            return (self.done[name] - at_start) / elapsed if elapsed > 0 and self.done[name] > at_start else nominal_rate(name)
        if elapsed < RATE_MIN_SPAN:
            return None
        start = max(now - RATE_WINDOW, began)
        base = [done for at, done in self.samples[name] if at <= start][-1]
        return (self.done[name] - base) / (now - start)

    def message(self):
        total = sum(self.total.values())
        # Totals become known as steps report them; what was shown is not taken back.
        self.shown = percent = max(self.shown, int(100 * sum(self.done.values()) / total) if total else 0)
        eta = 0
        steps = []
        for name in self.steps:
            state = self.state[name]
            step = dict(id=name, state=state)
            if state != 'done':
                # The running step at its measured rate, those not started at their nominal ones.
                rate = self.rate(name) if state == 'active' else nominal_rate(name)
                eta = eta + (self.total[name] - self.done[name]) / rate if eta is not None and rate else None
            if name == 'download' and state == 'active':
                step.update(done_bytes=self.done[name], total_bytes=self.total[name],
                            rate_bps=None if rate is None else int(rate))
            steps.append(step)
        return dict(screen='progress', percent=percent, eta_s=None if eta is None else int(eta), steps=steps)


class Transfer:
    """Only a network transfer owns this gate. Disk operations never wait here."""

    def __init__(self, server):
        self.server = server
        self.lock = threading.Condition()
        self.file = None
        self.state = 'running'

    @contextlib.contextmanager
    def active(self, name):
        with self.lock:
            self.file, self.state = name, 'running'
            self.server.show_progress()
        try:
            yield
            with self.lock:
                self.checkpoint()
                self.file = None
        finally:
            with self.lock:
                self.file = None
                self.server.show_progress()

    def checkpoint(self):
        with self.lock:
            while self.state == 'paused':
                # Match the session watchdog polling interval in boot/installer/init.
                if not self.lock.wait(timeout=10):
                    self.server.mark()
            if self.state == 'cancelling':
                raise RuntimeError('Download cancelled. Retry to continue. Partition changes have not been undone.')

    def action(self, kind):
        with self.lock:
            if not self.file or self.state == 'cancelling':
                return
            self.state = {'pause': 'paused', 'resume': 'running', 'cancel_download': 'cancelling'}[kind]
            self.lock.notify_all()
            self.server.show_progress()


class Server(tablet.Events):
    def __init__(self, send, installer=tablet.TabletInstaller, net='erhai-net', release=None, reboot=None,
                 installer_options=None, mark=None, latest_release=None, confirmed=False):
        self.send_line = send
        self.make = installer
        self.options = installer_options or {}
        self.net = net
        self.release = release or {}
        self.reboot_command = reboot or (lambda action: subprocess.run(['sh', '-c', f'sync; {action} -f']))
        self.latest_release = latest_release or tablet.latest_release
        self.preview_ota = False
        self.log = Log()
        self.lock = threading.RLock()
        self.host_busy = False
        self.history = []
        self.mode = self.layout = None
        self.sizes = {}   # GiB by system, of the layout chosen
        self.change = None   # what an update does to macOS (TabletInstaller.new_macos)
        self.target_release = None
        self.update_check = None
        self.confirmed = confirmed   # the user confirmed an update before this start, and has chosen nothing else since
        self.region = 'zh_CN'
        self.account = {}
        self.source, self.allow_relays = 'auto', False   # where GitHub's files come from, as the confirmation has it
        self.lang = 'zh'
        self.worker = None
        self.network_change = threading.Event()   # the user wants the download ended to choose another network
        self.progress = None
        self.transfer = Transfer(self)
        self.last_sent = 0.0
        self.esp = {}
        self.esp_ready = False
        self.probe = None
        self.stopping = False
        self.mark = mark or (lambda: subprocess.run([MARK]))
        self.saved_wifi = []
        self.pending_wifi_save = False
        self.proxy_raw = ''
        self.active_ip_cfg = None
        self.wifi_manage = False
        self.net_lock = threading.Lock()
        self.wifi_auto_stop = threading.Event()
        self.wifi_auto_thread = None
        self.wifi_auto_ssid = None
        self.auto_proc = None
        self.last_scan = []

    # Messages.

    def send(self, message, remember=True):
        if message['screen'] == 'wifi':
            # Even a page replayed from history must not lead back to the pre-install layout after partitioning.
            message['can_back'] = self.worker is None
        with self.lock:
            if self.host_busy and message['screen'] != 'host_busy':
                return
            self.send_line(json.dumps(message, separators=(',', ':')))
        if remember and message['screen'] not in ('progress', 'error'):
            if not self.history or self.history[-1]['screen'] != message['screen']:
                self.history.append(message)
            else:
                self.history[-1] = message

    def current(self):
        return self.history[-1] if self.history else None

    def resend(self):
        if self.current():
            self.send(self.current())

    def report(self, text):
        self.log.write(time.strftime('%H:%M:%S ') + text + '\n')

    # A computer that drives the session over USB.

    def yield_to_host(self):
        """Show that a computer works on the tablet, without a button that could end that, and whether it is shown: not while
        this side works, nor over its result, whose restart starts what it installed."""
        with self.lock:
            if not Path(HOST).exists():
                self.host_busy = False
                return False
            if (self.worker and self.worker.is_alive()) or (self.current() or {}).get('screen') == 'done':
                return False
            self.host_busy = True
            self.send(dict(screen='host_busy'), remember=False)
            return True

    def watch_host(self):
        while not Path(HOST).exists():
            time.sleep(1)
        self.yield_to_host()

    # The tablet.

    def start(self):
        confirmation = None
        with contextlib.redirect_stdout(self.log):
            try:
                if self.probe:
                    self.probe.cleanup()
                    self.probe = None
                self.probe = self.make('install', **self.options)
                self.probe.connect()
                self.esp = self.probe.read_esp()
                self.esp_ready = bool(self.esp)
                self.saved_wifi = list(self.esp.get('wifi') or [])
                self.stopped = self.esp.get('state') or {}
                self.region = self.stopped.get('region', self.region)
                self.send(self.welcome())
                if self.confirmed:
                    confirmation = self.carry_on()
                elif self.saved_wifi and not self.try_net_status():
                    self.start_auto_wifi()
            except Exception as error:
                self.fail('check', error)
        if confirmation:
            self.begin(confirmation)   # not above: the transaction has its own way into the log

    def carry_on(self):
        """What the user confirmed before this start, to begin now, or None. The versions say how far the update is: a package newer
        than what is installed brings its own environment first, and an environment newer than what is installed updates it. When
        the signed package is missing or inconsistent, stop before staging."""
        probe = self.probe
        if probe.modes(self.esp)[0] != 'update':
            return None
        installed, own = map(tablet.parse_version, (self.esp['version'].get('version'), self.release['version']))
        try:
            package = probe.take_package()
            target = tablet.parse_version(package['version'])
            need(installed and own and target and target >= own and target > installed, 'Unexpected desktop update version')
            if target > own:
                self.mode, self.target_release = 'update-installer', package
            else:
                need(package['environment'] == probe.own_env()[1], 'Desktop installer build mismatch')
                self.plan_update()
            self.allow_relays = package['relays']
        except Exception as error:
            self.confirmed = False
            raise ValueError(f'Desktop update rejected: {error}') from error
        if not self.lacks_network():
            return self.confirm()
        self.send(self.wifi(networks=self.scan()))
        return None

    def welcome(self, saved=False):
        probe = self.probe
        battery, charging = probe.power()
        layout = self.present_layout()
        systems = list(LAYOUT_SYSTEMS[layout]) if layout else ['android'] + (
            ['linux'] if probe.existing == 'linux' else [])
        version = (self.esp.get('version') or {}).get('version') if layout else None
        modes = probe.modes(self.esp)
        meminfo = probe.path('/proc/meminfo')
        ram = int(meminfo.read_text().split()[1]) * 1024 if meminfo.is_file() else 0
        disk = probe.table.sectors * 4096
        device = dict(model=probe.model['name'].upper(), ram_gb=round(ram / 1e9 / 4) * 4,
                      disk_gb=min((128, 256, 512, 1024), key=lambda size: abs(size * 1e9 - disk)), battery=battery,
                      charging=charging, unlocked=probe.fb.variable('unlocked') == 'yes', systems=systems)
        wifi_info = self.wifi_summary()
        installed = dict(version=version, layout=layout, finished=not self.stopped) if layout else None
        if installed and not self.stopped:
            installed['boot'] = probe.boot_choices(self.esp, systems)
            if saved and installed['boot']:
                installed['boot']['saved'] = True
        return dict(screen='welcome', device=device, version=self.release.get('version'),
                    macos=self.release.get('macos'),
                    installed=installed, modes=modes,
                    change=probe.macos_change(self.esp['version'])[1] if 'update' in modes and
                    self.esp['version'].get('macos') != self.release.get('macos') else None,
                    can_ota=bool('update' in modes and version and len(systems) <= 2 and 'state' not in self.esp
                                 and self.release.get('ota_public_key') and probe.ota_board), update_check=self.update_check,
                    wifi=wifi_info)

    def show_welcome(self, update_check=None):
        self.update_check = update_check
        self.history = []
        self.send(self.welcome())

    def check_for_update(self):
        try:
            assets = self.release.get('assets')
            if assets is None or assets == '':
                latest = self.latest_release(preview=True) if self.preview_ota else self.latest_release()
            else:
                need(isinstance(assets, str) and '/v' in assets, 'Invalid release assets URL')
                mirror = assets.rpartition('/v')[0]
                need(bool(mirror), 'Invalid release assets URL')
                if mirror != tablet.FORK_BASE:
                    latest = self.latest_release(mirror=mirror, preview=self.preview_ota)
                else:
                    latest = self.latest_release(preview=True) if self.preview_ota else self.latest_release()
        except Exception as error:
            self.report(f'Release check failed: {error}')
            self.mode = self.target_release = None
            detail = ' '.join(str(error).split())[:300] or type(error).__name__
            self.show_welcome(dict(state='error', detail=detail))
            return
        current = tablet.parse_version(self.release.get('version'))
        found = tablet.parse_version(latest['version']) if latest else None
        installed = tablet.parse_version((self.esp.get('version') or {}).get('version'))
        if not current or not installed:
            self.mode = self.target_release = None
            self.show_welcome(dict(state='error', detail='Invalid local version'))
            return
        if not found:
            self.mode = self.target_release = None
            self.show_welcome(dict(state='error', detail='No signed release on this channel'))
            return
        floor = max(current, installed)
        if found <= floor:
            self.mode = self.target_release = None
            self.show_welcome(dict(state='up_to_date', version='.'.join(map(str, floor))))
            return
        self.mode = 'update-installer'
        self.target_release = latest
        self.update_check = None
        self.send(self.confirm())

    def present_layout(self):
        """The layout the tablet has, also when boot_a does not hold it yet."""
        installed = self.probe.installed_layout()
        return installed and (self.stopped.get('layout') or installed)

    def planned(self, layout, sizes):
        return plan(self.probe.table, layout, 0, android_gib=sizes.get('android'), linux_gib=sizes.get('linux'))

    def sizes_with(self, layout):
        """The GiB of Android and Linux with LAYOUT: chosen, the ones they have now, or the default."""
        if layout == self.layout and self.sizes:
            return self.sizes
        if layout == self.present_layout():
            now = shares(self.probe.table, layout)
            if all(gib >= LEAST_GIB[system] for system, gib in now.items()):
                return now
        return shares(self.planned(layout, {}), layout)

    def layouts(self):
        """The layouts to choose from; each part is a system, its GiB and the least it can be given, None where the
        partitions stay as they are. Without regions to choose, only the sizes are asked."""
        probe, regions = self.probe, list(tablet.REGIONS)
        if self.mode == 'resize':
            name, regions = probe.installed_layout(), []
            system, gib, least = probe.can_give(name)
            macos = shares(probe.table, name)['macos']
            given = gib - self.sizes.get(system, gib)
            options = [dict(id=name, parts=[[system, gib - given, least], ['macos', macos + given, macos]])]
        elif self.mode == 'reinstall-macos':
            name = probe.installed_layout()
            options = [dict(id=name, parts=[[system, gib, None] for system, gib in shares(probe.table, name).items()])]
        else:
            options = [dict(id=name, parts=[[system, gib, LEAST_GIB[system]] for system, gib in
                                            shares(self.planned(name, self.sizes_with(name)), name).items()])
                       for name in LAYOUTS]
        names = [option['id'] for option in options]
        selected = next(name for name in (self.layout, self.stopped.get('layout'), names[0]) if name in names)
        return dict(screen='layouts', disk_gb=probe.table.sectors * 4096 // GIB, options=options, selected=selected,
                    region=self.region, regions=regions)

    def download_bytes(self):
        if self.mode in ('check-update', 'update-installer'):
            return (self.target_release or {}).get('image_size') or INSTALLER_DOWNLOAD_BYTES
        if self.mode == 'update' and not self.change:
            return self.probe.assembly()['update_bytes']() + (0 if self.esp.get('environment') else INSTALLER_DOWNLOAD_BYTES)
        return NOMINAL_BYTES['download']

    def saved_wifi_public(self):
        return [dict(ssid=p['ssid'], has_psk=bool(p.get('psk')), ip_mode=p.get('ip_mode', 'dhcp'),
                     ip=p.get('ip', ''), gateway=p.get('gateway', ''), dns=p.get('dns', ''),
                     proxy=p.get('proxy', '')) for p in self.saved_wifi]

    def find_saved_wifi(self, ssid):
        return next((p for p in self.saved_wifi if p['ssid'] == ssid), None)

    def format_status(self, raw):
        if not isinstance(raw, dict) or raw.get('state') != 'COMPLETED' or not raw.get('ip'):
            return None
        ip = raw.get('ip') or ''
        prefix = raw.get('prefix')
        prefix = prefix if isinstance(prefix, int) and prefix > 0 else 0
        cidr = f'{ip}/{prefix}' if prefix else ip
        dns = raw.get('dns')
        dns_str = ', '.join(dns) if isinstance(dns, list) else (dns or '')
        ip_mode = self.active_ip_cfg[0] if self.active_ip_cfg else 'dhcp'
        return dict(state='connected', ssid=raw.get('ssid') or '', ip=ip, prefix=prefix, cidr=cidr,
                    gateway=raw.get('gateway') or '', dns=dns_str, proxy=self.proxy_raw, ip_mode=ip_mode)

    def try_net_status(self):
        try:
            with self.net_lock:
                raw = json.loads(self.erhai_net('status'))
            return self.format_status(raw)
        except (OSError, RuntimeError, ValueError, AttributeError, subprocess.TimeoutExpired):
            return None

    def wifi_summary(self):
        if self.wifi_auto_ssid:
            return dict(state='connecting', ssid=self.wifi_auto_ssid, ip='', prefix=0, cidr='',
                        gateway='', dns='', proxy=self.proxy_raw, ip_mode='dhcp')
        return self.try_net_status()

    def wifi(self, networks=None, connecting=None, error=None, connected=_UNSET):
        previous = self.current() if self.current() and self.current()['screen'] == 'wifi' else {}
        if networks is None:
            networks = previous.get('networks', self.last_scan)
        if connected is _UNSET:
            if connecting:
                connected = None
            elif error:
                connected = previous.get('connected')
            else:
                connected = self.try_net_status()
        return dict(screen='wifi', networks=networks, connecting=connecting, error=error,
                    download_mib=self.download_bytes() >> 20,
                    connected=connected, saved=self.saved_wifi_public(), manage=self.wifi_manage)

    def online(self):
        try:
            with self.net_lock:
                status = json.loads(self.erhai_net('status'))
            return status.get('state') == 'COMPLETED' and bool(status.get('ip'))
        except (RuntimeError, ValueError, AttributeError):
            return False

    def erhai_net(self, *args, auto=False):
        if auto:
            proc = subprocess.Popen([self.net, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            self.auto_proc = proc
            try:
                out, _ = proc.communicate(timeout=120)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.communicate()
                raise
            finally:
                if self.auto_proc is proc:
                    self.auto_proc = None
            rc = proc.returncode
        else:
            result = subprocess.run([self.net, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
            out, rc = result.stdout, result.returncode
        self.report(f'erhai-net {args[0]}: exit {rc}')
        if rc:
            raise RuntimeError(out.strip())
        return out

    def scan(self, auto=False):
        networks = []
        try:
            with self.net_lock:
                out = self.erhai_net('scan', auto=auto)
            for line in out.splitlines():
                if line.strip():
                    item = json.loads(line)
                    networks.append(dict(ssid=item['ssid'], signal=item.get('signal', 0), secure=item.get('secure', True)))
        except (RuntimeError, ValueError, KeyError, OSError, subprocess.TimeoutExpired) as error:
            self.report(f'Wi-Fi scan failed: {error}')
        self.last_scan = networks
        return networks

    def ip_cli_args(self, ip_mode, norm_ip, norm_gw, norm_dns):
        args = []
        if ip_mode == 'static' and norm_ip:
            args += ['--ip', norm_ip]
        if norm_gw:
            args += ['--gateway', norm_gw]
        if norm_dns:
            args += ['--dns', norm_dns]
        return args

    def persist_wifi(self):
        """Write saved_wifi to macos_esp if present, or mark pending until a fresh install creates the ESP."""
        if not self.probe:
            return
        try:
            saved = self.probe.save_wifi(self.saved_wifi)
            self.pending_wifi_save = not saved and bool(self.saved_wifi)
        except Exception as error:
            self.report(f'Wi-Fi profiles not saved to ESP: {error}')

    def stop_auto_wifi(self):
        self.wifi_auto_stop.set()
        proc = self.auto_proc
        if proc is not None:
            try:
                proc.terminate()
            except OSError:
                pass
        thread = self.wifi_auto_thread
        if thread and thread.is_alive() and thread is not threading.current_thread():
            thread.join(timeout=5)
        self.wifi_auto_ssid = None

    def refresh_if_showing(self, screens):
        cur = self.current()
        if not cur or cur.get('screen') not in screens:
            return
        if cur['screen'] == 'welcome' and self.probe:
            self.send(self.welcome())
        elif cur['screen'] == 'wifi':
            self.send(self.wifi(connecting=self.wifi_auto_ssid))

    def start_auto_wifi(self):
        self.wifi_auto_stop.clear()
        self.wifi_auto_thread = threading.Thread(target=self.auto_connect_worker, daemon=True)
        self.wifi_auto_thread.start()

    def auto_connect_worker(self):
        try:
            scanned = self.scan(auto=True)
            if self.wifi_auto_stop.is_set():
                return
            visible = {n['ssid'] for n in scanned}
            candidates = [p for p in self.saved_wifi if p['ssid'] in visible]
            candidates += [p for p in self.saved_wifi if p['ssid'] not in visible and p.get('hidden')]
            for profile in candidates:
                if self.wifi_auto_stop.is_set():
                    return
                ssid = profile['ssid']
                ip_mode = profile.get('ip_mode', 'dhcp')
                validated = validate_ip_params(ip_mode, profile.get('ip', ''), profile.get('gateway', ''),
                                               profile.get('dns', ''))
                if validated is None:
                    continue
                norm_ip, norm_gw, norm_dns = validated
                proxy_raw = (profile.get('proxy') or '').strip()
                proxy_match = PROXY.fullmatch(proxy_raw) if proxy_raw else None
                if proxy_raw and not (proxy_match and 1 <= int(proxy_match[2]) <= 65535):
                    continue
                self.wifi_auto_ssid = ssid
                self.refresh_if_showing(('welcome', 'wifi'))
                prev_proxy = self.proxy_raw
                self.apply_proxy_raw(proxy_raw)
                args = ['connect', *self.ip_cli_args(ip_mode, norm_ip, norm_gw, norm_dns), '--', ssid, profile.get('psk', '')]
                try:
                    with self.net_lock:
                        if self.wifi_auto_stop.is_set():
                            self.apply_proxy_raw(prev_proxy)
                            return
                        self.erhai_net(*args, auto=True)
                    if proxy_raw:
                        socket.create_connection((proxy_match[1].strip('[]'), int(proxy_match[2])),
                                                 timeout=PROXY_TIMEOUT).close()
                except (OSError, RuntimeError, subprocess.TimeoutExpired):
                    self.apply_proxy_raw(prev_proxy)
                    if self.wifi_auto_stop.is_set():
                        return
                    continue
                self.active_ip_cfg = (ip_mode, norm_ip, norm_gw, norm_dns)
                self.wifi_auto_ssid = None
                self.refresh_if_showing(('welcome', 'wifi'))
                return
        except Exception as error:
            self.report(f'Auto Wi-Fi failed: {error}')
        finally:
            if self.wifi_auto_ssid is not None:
                self.wifi_auto_ssid = None
                if not self.wifi_auto_stop.is_set():
                    self.refresh_if_showing(('welcome', 'wifi'))

    def apply_proxy_raw(self, raw):
        raw = (raw or '').strip()
        if not raw:
            self.proxy_raw = ''
            self.use_proxy(None)
            return True
        match = PROXY.fullmatch(raw)
        if not (match and 1 <= int(match[2]) <= 65535):
            return False
        self.proxy_raw = f'{match[1]}:{int(match[2])}'
        self.use_proxy(f'http://{self.proxy_raw}')
        return True

    def connect(self, ssid, psk, proxy='', ip_mode='dhcp', ip='', gateway='', dns='', remember=False):
        self.stop_auto_wifi()
        if not validate_ssid(ssid):
            self.send(self.wifi(error='ssid'))
            return
        typed = (proxy or '').strip()
        proxy_match = PROXY.fullmatch(typed) if typed else None
        if typed and not (proxy_match and 1 <= int(proxy_match[2]) <= 65535):
            self.send(self.wifi(error='proxy'))
            return
        validated = validate_ip_params(ip_mode or 'dhcp', ip, gateway, dns)
        if validated is None:
            self.send(self.wifi(error='ip'))
            return
        norm_ip, norm_gw, norm_dns = validated
        ip_mode = ip_mode or 'dhcp'
        saved = self.find_saved_wifi(ssid)
        connected = None if psk else self.try_net_status()
        effective_psk = psk if psk else (saved['psk'] if saved else '')
        same_link = bool(connected and connected['ssid'] == ssid and not psk)
        prev_proxy = self.proxy_raw
        self.apply_proxy_raw(typed)
        self.send(self.wifi(connecting=ssid))
        ip_args = self.ip_cli_args(ip_mode, norm_ip, norm_gw, norm_dns)
        try:
            if same_link:
                need_reconfig = (self.active_ip_cfg != (ip_mode, norm_ip, norm_gw, norm_dns)) or (not typed and not connected.get('dns'))
                if need_reconfig:
                    with self.net_lock:
                        self.erhai_net('configure', *ip_args)
            else:
                with self.net_lock:
                    self.erhai_net('connect', *ip_args, '--', ssid, effective_psk)
        except RuntimeError as error:
            self.apply_proxy_raw(prev_proxy)
            reason = str(error).split()[0] if str(error).split() else 'timeout'
            self.send(self.wifi(error=reason if reason in ('auth', 'dhcp', 'dns', 'ip', 'timeout') else 'timeout'))
            return
        except subprocess.TimeoutExpired:
            self.apply_proxy_raw(prev_proxy)
            self.send(self.wifi(error='timeout'))
            return
        if typed:
            try:
                socket.create_connection((proxy_match[1].strip('[]'), int(proxy_match[2])), timeout=PROXY_TIMEOUT).close()
            except OSError as error:
                self.report(f'HTTP proxy: {error}')
                self.apply_proxy_raw(prev_proxy)
                self.send(self.wifi(error='proxy'))
                return
        self.active_ip_cfg = (ip_mode, norm_ip, norm_gw, norm_dns)
        if remember:
            visible = {n['ssid'] for n in (self.current() or {}).get('networks', self.last_scan)}
            hidden = ssid not in visible and (saved.get('hidden', True) if saved else True)
            profile = dict(ssid=ssid, psk=effective_psk, ip_mode=ip_mode,
                           ip=norm_ip if ip_mode == 'static' else '',
                           gateway=norm_gw, dns=norm_dns, proxy=self.proxy_raw, hidden=hidden)
            self.saved_wifi = [profile] + [p for p in self.saved_wifi if p['ssid'] != ssid]
            self.saved_wifi = self.saved_wifi[:tablet.WIFI_MAX]
            self.persist_wifi()
        if self.history and self.history[0].get('screen') == 'welcome' and self.probe:
            self.history[0] = self.welcome()
        if self.wifi_manage:
            self.send(self.wifi(connecting=None, error=None))
            return
        # Back from the next screen shows the list, not the connection that has finished.
        self.history[-1] = self.wifi()
        if self.mode == 'check-update':
            self.check_for_update()
        elif self.confirmed:
            self.begin(self.confirm())
        else:
            self.send(self.confirm())

    def disconnect_wifi(self):
        self.stop_auto_wifi()
        try:
            with self.net_lock:
                self.erhai_net('disconnect')
        except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
            self.report(f'Wi-Fi disconnect failed: {error}')
        self.apply_proxy_raw('')
        self.active_ip_cfg = None
        if self.history and self.history[0].get('screen') == 'welcome' and self.probe:
            self.history[0] = self.welcome()
        self.send(self.wifi(connecting=None, error=None, connected=None))

    def forget_wifi(self, ssid):
        self.saved_wifi = [p for p in self.saved_wifi if p['ssid'] != ssid]
        self.persist_wifi()
        self.send(self.wifi(connecting=None, error=None))

    def use_proxy(self, url):
        """Requests of this process and of the programs it starts go through URL, or straight out when it is None."""
        for name in ('http_proxy', 'https_proxy', 'HTTP_PROXY', 'HTTPS_PROXY'):
            if url:
                os.environ[name] = url
            else:
                os.environ.pop(name, None)
        # urlopen keeps the opener, and with it the proxies, it built at its first call.
        urllib.request.install_opener(None)
        self.report(f'HTTP proxy: {url or "none"}')

    def confirm(self):
        probe = self.probe
        installed = probe.installed_layout()
        had = set(LAYOUT_SYSTEMS[installed]) if installed else {'android'} | (
            {'linux'} if probe.existing == 'linux' else set())
        layout = self.layout or installed
        keep, erase = [], []
        if self.mode == 'install':
            erase = ['android_data'] + [f'{s}_data' for s in ('linux', 'macos') if s in had]
            keep = ['android_system'] if 'android' in LAYOUT_SYSTEMS[layout] else []
            table = self.planned(layout, self.sizes)
        elif self.mode == 'reinstall-macos':
            erase = ['macos_data']
            keep = [k for s, k in (('android', 'android_data'), ('android', 'android_system'), ('linux', 'linux_data'))
                    if s in had]
            table = probe.table
        elif self.mode == 'resize':
            erase = ['android_data'] if 'android' in self.sizes else []
            keep = [k for s, k in (('android', 'android_data'), ('android', 'android_system'), ('linux', 'linux_data'),
                                   ('macos', 'macos_data')) if s in had and k not in erase]
            table = give_to_macos(probe.table, android_gib=self.sizes.get('android'), linux_gib=self.sizes.get('linux'))
        elif self.mode == 'update':
            keep = [k for s, k in (('android', 'android_data'), ('android', 'android_system'), ('linux', 'linux_data'),
                                   ('macos', 'macos_data')) if s in had]
            table = probe.table
        elif self.mode == 'update-installer':
            keep = [k for s, k in (('android', 'android_data'), ('android', 'android_system'), ('linux', 'linux_data'),
                                   ('macos', 'macos_data')) if s in had]
            layout, table = None, None
        else:
            erase, keep, layout, table = ['all'], ['android_system'], None, None
        sizes = [] if table is None else [[system, gib] for system, gib in reversed(shares(table, layout).items())]
        progress = self.new_progress()
        seconds = sum(progress.total[n] / nominal_rate(n) for n in progress.steps)
        return dict(screen='confirm', mode=self.mode, erase=erase, keep=keep, sizes=sizes, minutes=max(1, round(seconds / 60)),
                    reserved=self.reserved(layout), change=self.shown_change(), relays=list(self.relays()),
                    target_version=self.target_release['version'] if self.target_release else None)

    def relays(self):
        """The relays of GitHub's files to offer, by the name shown."""
        if self.mode in ('restore-android', 'resize') or 'image' in (self.target_release or {}):
            return {}
        return {urllib.parse.urlsplit(relay).netloc: relay for relay in self.probe.assembly()['RELAYS']}

    def shown_change(self):
        return self.change and {key: self.change[key] for key in ('from', 'to', 'gib')}

    def reserved(self, layout):
        """The systems whose partitions an installation creates empty, for their own projects to install."""
        return ['linux'] if self.mode == 'install' and 'linux' in LAYOUT_SYSTEMS[layout] else []

    def new_progress(self):
        totals = dict(download=self.download_bytes())
        if self.mode == 'restore-android':
            totals['boot'] = 200 << 20
        elif self.mode == 'resize':
            totals['partition'] = 2 * self.probe.store_bytes()   # written, then read back
        return Progress(STEPS['new-macos' if self.change else self.mode], totals)

    def show_progress(self):
        battery, charging = self.probe.power()
        with self.transfer.lock:
            message = self.progress.message()
            if self.transfer.file:
                for step in message['steps']:
                    if step['id'] == 'download' and step['state'] == 'active':
                        step.update(file=self.transfer.file, transfer=self.transfer.state)
                        if self.transfer.state != 'running':
                            message['eta_s'] = step['rate_bps'] = None
            self.send(dict(message, mode=self.mode, battery=battery, charging=charging))

    # Events from the transaction (tablet.Events).

    def step(self, name):
        self.report('STEP ' + name)
        self.progress.activate(name)
        self.mark()
        self.flush_log()
        self.show_progress()

    def transferred(self, name, done, total):
        if name == 'download' and self.network_change.is_set():
            return False   # ends the download
        if name == 'assemble' and total:
            # The assembly counts its stages, not bytes: weigh them as the step's nominal bytes.
            done, total = NOMINAL_BYTES['assemble'] * done // total, NOMINAL_BYTES['assemble']
        self.progress.update(name, done, total)
        now = time.monotonic()
        if now - self.last_sent >= 0.5:
            self.last_sent = now
            self.mark()
            self.show_progress()

    def flush_log(self):
        """Copy the log to the ESP once it holds the installer's directory. Returns its path there, None when it was not copied."""
        installer = getattr(self, 'installer', None)
        if installer is None or not installer.has_esp():
            return None
        state = getattr(installer, 'state', None) or {}
        if not (state.get('esp') or self.esp_ready):
            return None
        try:
            with installer.esp(write=True) as root:
                if (root / tablet.DIR).is_dir():
                    installer.put_bytes(root, tablet.LOG, self.log.text().encode())
                    if self.pending_wifi_save and self.saved_wifi:
                        cleaned = tablet.normalize_wifi_profiles(self.saved_wifi)
                        payload = json.dumps(dict(version=1, networks=cleaned), ensure_ascii=False, indent=2).encode('utf-8') + b'\n'
                        installer.put_bytes(root, tablet.WIFI, payload)
                        self.pending_wifi_save = False
                    self.esp_ready = True
                    return tablet.LOG
        except Exception as error:
            self.report(f'Log not copied to the ESP: {error}')
        return None

    # The transaction.

    def plan_update(self):
        self.mode = 'update'
        self.change = self.probe.new_macos()
        self.layout = self.probe.installed_layout()

    def begin(self, confirmation=None):
        """Start the transaction. CONFIRMATION, of one confirmed before this start, is not shown: Back and Retry lead to it."""
        if confirmation:
            self.history.append(confirmation)
        self.network_change.clear()
        self.worker = threading.Thread(target=self.run, daemon=True)
        self.worker.start()

    def run(self):
        self.progress = self.new_progress()
        self.show_progress()
        try:
            with contextlib.redirect_stdout(self.log):
                options = dict(self.options, events=self)
                options['layout'] = self.layout
                options['sizes'] = self.sizes
                options['region'] = self.region
                if self.account:
                    options['account'] = self.account
                if self.mode == 'update-installer' and self.target_release:
                    options['target_release'] = self.target_release
                if self.allow_relays and self.source != 'github' and (relays := self.relays()):
                    options.update(relays=tuple(relays.values()), first_relay=relays.get(self.source))
                self.installer = self.make(self.mode, **options)
                self.installer.run()
        except InterruptedError:   # the download ended for change_network, and the disk is read-only again
            self.progress = None
            self.history.pop()   # the confirmation, which follows the Wi-Fi screen
            self.send(self.wifi(networks=self.scan()))
            return
        except Exception as error:
            self.fail(self.active_step(), error)
            return
        self.progress.finish()
        self.show_progress()
        self.flush_log()
        if self.mode == 'restore-android' and self.installer.android == 'b':
            note = 'slot-b'
        else:
            note = 'unmarked' if self.installer.boot_unmarked else None
        # The interface sends reboot when its countdown ends or the button is pressed; no countdown over a note to read.
        self.send(dict(screen='done', mode=self.mode,
                       reboot_in=0 if (note or (self.mode == 'update-installer' and not self.confirmed)) else REBOOT_SECONDS,
                       reserved=self.reserved(self.installer.args.layout), note=note,
                       target_version=(self.target_release or {}).get('version') if self.mode == 'update-installer' else None))

    def active_step(self):
        if self.progress is None:
            return 'check'
        active = [n for n in self.progress.steps if self.progress.state[n] == 'active']
        return active[-1] if active else self.progress.steps[0]

    def fail(self, step, error):
        self.report('ERROR ' + ''.join(traceback.format_exception(error)))
        log = self.flush_log()
        detail = ' '.join(str(error).split())[:300] or type(error).__name__
        self.send(dict(screen='error', step=step, detail=detail, log=log))

    # Actions from the interface.

    def handle(self, action):
        # A fault in any action ends on the error screen, not a frozen one with the interface gone.
        try:
            self.dispatch(action)
        except Exception as error:
            self.fail(self.active_step(), error)

    def dispatch(self, action):
        self.mark()
        kind = action.get('action')
        self.report('ACTION ' + kind)
        if kind in ('pause', 'resume', 'cancel_download'):
            if self.network_change.is_set():
                return
            self.transfer.action(kind)
            return
        if self.worker and self.worker.is_alive() and kind not in ('lang',):
            if kind == 'change_network' and self.active_step() == 'download':
                self.network_change.set()
                self.transfer.action('resume')
            return
        screen = (self.current() or {}).get('screen')
        if kind == 'lang':
            # The interface switches by itself; the language goes into the log only.
            self.lang = action.get('value', self.lang)
            return
        if self.yield_to_host():
            return
        if screen == 'welcome':
            self.confirmed = False
        if kind == 'default_system' and screen == 'welcome':
            boot = (self.current()['installed'] or {}).get('boot')
            target = action.get('value')
            if boot and target in boot['systems'] and target != boot['default']:
                self.history.clear()   # Retry must re-read the menu even if unmount failed after the rename.
                with contextlib.redirect_stdout(self.log):
                    self.probe.set_default_system(target)
                    self.esp = self.probe.read_esp()
                if self.esp.get('default') != target:
                    raise RuntimeError('Could not verify the default system on the ESP')
                self.send(self.welcome(saved=True))
        elif kind in ('check_update', 'check_preview') and screen == 'welcome' and self.current().get('can_ota'):
            self.wifi_manage = False
            self.layout, self.sizes = None, {}
            self.account = {}
            self.preview_ota = kind == 'check_preview'
            self.mode = 'check-update'
            self.change = None
            self.target_release = None
            if self.update_check is not None:
                self.update_check = None
                if self.history and self.history[0].get('screen') == 'welcome':
                    self.history[0] = self.welcome()
            if not self.online():
                self.send(self.wifi(networks=self.scan()))
            else:
                self.check_for_update()
        elif kind == 'change_network' and screen == 'welcome':
            # The release check failed; it runs again once a network is joined.
            self.mode = 'check-update'
            self.send(self.wifi(networks=self.scan()))
        elif kind == 'mode' and screen == 'welcome' and action.get('value') in ('install', 'update', 'restore-android', 'reinstall-macos', 'resize'):
            self.wifi_manage = False
            self.mode = action['value']
            self.change = None
            self.target_release = None
            if self.update_check is not None:
                self.update_check = None
                if self.history and self.history[0].get('screen') == 'welcome':
                    self.history[0] = self.welcome()
            self.account = {}
            self.layout, self.sizes = None, {}
            if self.mode in ('install', 'reinstall-macos', 'resize'):
                self.send(self.layouts())
            elif self.mode == 'update':
                self.plan_update()
                self.send(self.wifi(networks=self.scan()) if self.lacks_network() else self.confirm())
            else:
                self.send(self.confirm())
        elif kind == 'layout' and screen == 'layouts' and self.mode == 'resize':
            system, gib, least = self.probe.can_give(self.probe.installed_layout())
            if least <= action['sizes'][system] < gib:
                self.sizes = {system: action['sizes'][system]}
                self.history[-1] = self.layouts()   # what Back shows
                self.send(self.confirm())
        elif kind == 'layout' and screen == 'layouts':
            self.layout, self.sizes = action['id'], action.get('sizes') or {}
            self.region = action.get('region', self.region)
            self.history[-1] = self.layouts()   # what Back shows
            self.send(dict(screen='account', error=None))
        elif kind in ('account', 'default_account') and screen == 'account':
            self.account = {}
            if kind == 'account':
                user, password = action['user'], action['password']
                fault = seed_settings.account_fault(user, password) or (password != action['confirm'] and 'password')
                if fault:
                    self.send(dict(screen='account', error=fault))
                    return
                self.account = dict(user=user, password=password)
            # Back from the next screen shows the fields, not a fault that has been corrected.
            self.history[-1] = dict(screen='account', error=None)
            self.send(self.wifi(networks=self.scan()) if not self.online() else self.confirm())
        elif kind == 'wifi_open' and screen == 'welcome':
            self.wifi_manage = True
            networks = self.last_scan if self.wifi_auto_ssid else self.scan()
            self.send(self.wifi(networks=networks, connecting=self.wifi_auto_ssid))
        elif kind == 'wifi_scan' and screen == 'wifi':
            self.stop_auto_wifi()
            self.send(self.wifi(networks=self.scan()))
        elif kind == 'wifi_connect' and screen == 'wifi':
            self.connect(action.get('ssid', ''), action.get('psk', ''), action.get('proxy', ''),
                         ip_mode=action.get('ip_mode', 'dhcp'), ip=action.get('ip', ''),
                         gateway=action.get('gateway', ''), dns=action.get('dns', ''),
                         remember=bool(action.get('remember', False)))
        elif kind == 'wifi_disconnect' and screen == 'wifi':
            self.disconnect_wifi()
        elif kind == 'wifi_forget' and screen == 'wifi':
            self.forget_wifi(action.get('ssid', ''))
        elif kind == 'confirm' and screen == 'confirm':
            with self.lock:
                if self.yield_to_host():
                    return
                self.source, self.allow_relays = action.get('source', 'auto'), action.get('relays') is True
                self.begin()
        elif kind in ('back', 'retry'):
            self.back()
        elif kind in ('reboot', 'poweroff') and not self.stopping:
            # The countdown and the button may both send it: the first one counts.
            self.stopping = True
            self.flush_log()
            in_b = kind == 'reboot' and self.current() and self.current().get('note') == 'slot-b'
            self.reboot_command('reboot-bootloader' if in_b else kind)

    def back(self):
        """From an error, the screen before it; elsewhere, the screen before this one."""
        if not self.history:
            self.start()
            return
        if self.history and self.history[-1]['screen'] in ('confirm',) and self.progress is not None:
            self.progress = None
            if self.mode == 'update':
                self.change = self.probe.new_macos()   # none is left once the new system was committed
                self.esp = self.probe.read_esp()
            if self.lacks_network():
                self.history.pop()   # the confirmation, which follows the Wi-Fi screen
                self.send(self.wifi(networks=self.scan()))
            else:
                self.send(self.confirm())
            return
        if len(self.history) > 1:
            popped = self.history.pop()
            if popped.get('screen') == 'wifi':
                self.wifi_manage = False
        if self.history and self.history[-1].get('screen') == 'welcome' and self.probe:
            self.history[-1] = self.welcome()
        self.resend()

    def lacks_network(self):
        """Whether the transaction chosen has something to download, and nothing to do it with yet."""
        if self.mode in ('restore-android', 'resize') or 'image' in (self.target_release or {}) or self.online():
            return False
        return self.mode != 'update' or bool(self.change) or not self.probe.update_held()


def main():
    release = json.loads(RELEASE.read_text()) if RELEASE.is_file() else {}
    ui = subprocess.Popen([UI], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def send(line):
        ui.stdin.write(line + '\n')
        ui.stdin.flush()

    server = Server(send, release=release, confirmed='erhai.update' in Path('/proc/cmdline').read_text().split())
    server.start()
    threading.Thread(target=server.watch_host, daemon=True).start()
    for line in ui.stdout:
        try:
            action = json.loads(line)
        except json.JSONDecodeError:
            server.report('Unreadable message from the interface')
            continue
        server.handle(action)
    sys.exit(ui.wait())


if __name__ == '__main__':
    main()
