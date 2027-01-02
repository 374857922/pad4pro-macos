#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""erhai-net against a stand-in for wpa_supplicant's control socket, which answers each request at its sender's address,
and its check that names resolve after the lease."""
import contextlib
import importlib.machinery
import importlib.util
import io
import json
import os
from pathlib import Path
import socket
import tempfile
import threading
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]


def load():
    loader = importlib.machinery.SourceFileLoader('erhai_net', str(REPO / 'boot/installer/erhai-net'))
    spec = importlib.util.spec_from_loader('erhai_net', loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


class ControlSocket(unittest.TestCase):
    def test_requests_get_their_replies(self):
        net = load()
        with tempfile.TemporaryDirectory() as tmp:
            net.CTRL = Path(tmp)
            server = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            server.bind(str(net.CTRL / 'wlan0'))
            replies = {'STATUS': 'wpa_state=COMPLETED\nssid=home\nip_address=10.0.0.2\n'}

            def answer():
                for _ in replies:
                    request, sender = server.recvfrom(4096)
                    server.sendto(replies[request.decode()].encode(), sender)
            thread = threading.Thread(target=answer, daemon=True)
            thread.start()
            wpa = net.Supplicant('wlan0')
            self.assertEqual(wpa.status(), {'wpa_state': 'COMPLETED', 'ssid': 'home', 'ip_address': '10.0.0.2'})
            thread.join(5)
            server.close()

    def test_scan_preserves_trailing_space_in_last_ssid(self):
        net = load()
        with mock.patch.object(net, 'CTRL'), mock.patch.object(net.socket, 'socket'):
            wpa = net.Supplicant('wlan0')
        wpa.sock.recv.side_effect = [
            b'OK\n', b'OK\n', b'<3>CTRL-EVENT-SCAN-RESULTS',
            b'bssid / frequency / signal level / flags / ssid\n'
            b'ap1\t5180\t-45\t[ESS]\tHome\n'
            b'ap2\t5180\t-65\t[ESS]\tHome \n',
        ]
        with contextlib.redirect_stdout(io.StringIO()) as output:
            net.scan(wpa)
        self.assertEqual([json.loads(line)['ssid'] for line in output.getvalue().splitlines()], ['Home', 'Home '])

    def test_quotes_and_backslashes_reach_both_passphrase_fields_literally(self):
        net = load()
        wpa = mock.Mock()
        wpa.request.side_effect = lambda command: '0' if command == 'ADD_NETWORK' else 'OK'
        wpa.status.return_value = {'wpa_state': 'COMPLETED'}
        with mock.patch.object(net.subprocess, 'run', return_value=mock.Mock(returncode=0)), \
                mock.patch.object(net, 'check_names'), mock.patch.object(net, 'set_clock'):
            net.connect(wpa, 'home', r'abc"def\ghi')
        wpa.request.assert_any_call(r'SET_NETWORK 0 psk "abc"def\ghi"')
        wpa.request.assert_any_call(r'SET_NETWORK 0 sae_password "abc"def\ghi"')

    def test_events_arriving_during_request_are_buffered(self):
        net = load()
        with tempfile.TemporaryDirectory() as tmp:
            net.CTRL = Path(tmp)
            server = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            server.bind(str(net.CTRL / 'wlan0'))

            def answer():
                # 1) STATUS receives an unsolicited WRONG_KEY event ahead of its reply.
                req, sender = server.recvfrom(4096)
                self.assertEqual(req, b'STATUS')
                server.sendto(b'<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid="home" auth_failures=1 reason=WRONG_KEY', sender)
                server.sendto(b'wpa_state=SCANNING\n', sender)
                # 2) SCAN receives CTRL-EVENT-SCAN-RESULTS ahead of OK.
                req, sender = server.recvfrom(4096)
                self.assertEqual(req, b'SCAN')
                server.sendto(b'<3>CTRL-EVENT-SCAN-RESULTS', sender)
                server.sendto(b'OK\n', sender)

            thread = threading.Thread(target=answer, daemon=True)
            thread.start()
            wpa = net.Supplicant('wlan0')
            self.assertEqual(wpa.status(), {'wpa_state': 'SCANNING'})
            self.assertIn('reason=WRONG_KEY', wpa.event())
            self.assertEqual(wpa.request('SCAN'), 'OK')
            self.assertEqual(wpa.event(), 'CTRL-EVENT-SCAN-RESULTS')
            thread.join(5)
            server.close()


class Names(unittest.TestCase):
    def test_a_lease_without_dns_needs_a_proxy_given_by_address(self):
        net = load()
        cases = [('', None, 'dns'), ('', 'http://proxy.lan:7890', 'dns'), ('', 'http://192.168.1.2:7890', None),
                 ('', 'http://[fd00::2]:7890', None), ('nameserver 192.168.1.1\n', None, None)]
        with tempfile.TemporaryDirectory() as tmp:
            net.RESOLV = Path(tmp) / 'resolv.conf'
            for resolv, proxy, reason in cases:
                net.RESOLV.write_text(resolv)
                proxies = {'http_proxy': proxy, 'https_proxy': proxy} if proxy else {}
                with mock.patch.dict(os.environ, proxies, clear=True):
                    if reason:
                        with self.assertRaises(SystemExit, msg=proxy) as stop:
                            net.check_names()
                        self.assertEqual(stop.exception.code, reason)
                    else:
                        net.check_names()


class IPConfig(unittest.TestCase):
    def test_validate_ip_config_accepts_and_rejects_addresses(self):
        net = load()
        iface, gw, dns = net.validate_ip_config('192.168.33.50', '192.168.33.2', '223.5.5.5, 1.1.1.1')
        self.assertEqual(str(iface), '192.168.33.50/24')
        self.assertEqual(str(gw), '192.168.33.2')
        self.assertEqual(dns, ['223.5.5.5', '1.1.1.1'])
        for bad in [('192.168.33.0/24', '', ''), ('192.168.33.50/24', '10.0.0.1', ''),
                    ('192.168.33.50/24', '192.168.33.50', ''), ('127.0.0.1/8', '', ''),
                    ('', '', '1.1.1.1,8.8.8.8,9.9.9.9,223.5.5.5')]:
            with self.assertRaises(SystemExit) as stop:
                net.validate_ip_config(*bad)
            self.assertEqual(stop.exception.code, 'ip')

    def test_apply_ip_static_and_dhcp_gateway_override(self):
        net = load()
        with tempfile.TemporaryDirectory() as tmp:
            net.RESOLV = Path(tmp) / 'resolv.conf'
            calls = []

            def fake_run(cmd, **kwargs):
                calls.append(cmd)
                return mock.Mock(returncode=0)

            with mock.patch.object(net.subprocess, 'run', side_effect=fake_run), \
                 mock.patch.object(net, 'set_clock'):
                net.apply_ip('wlan0', '192.168.33.50/24', '192.168.33.2', '223.5.5.5,1.1.1.1')
            self.assertIn(['ip', 'addr', 'add', '192.168.33.50/24', 'dev', 'wlan0'], calls)
            self.assertIn(['ip', 'route', 'add', 'default', 'via', '192.168.33.2', 'dev', 'wlan0'], calls)
            self.assertEqual(net.read_resolv(), ['223.5.5.5', '1.1.1.1'])

            calls.clear()
            with mock.patch.object(net.subprocess, 'run', side_effect=fake_run), \
                 mock.patch.object(net, 'iface_ipv4', return_value=('192.168.33.88', 24)), \
                 mock.patch.object(net, 'set_clock'):
                net.apply_ip('wlan0', '', '192.168.33.2', '8.8.8.8')
            self.assertTrue(any(c[0] == 'udhcpc' for c in calls))
            self.assertIn(['ip', 'route', 'add', 'default', 'via', '192.168.33.2', 'dev', 'wlan0'], calls)
            self.assertEqual(net.read_resolv(), ['8.8.8.8'])

    def test_configure_and_disconnect(self):
        net = load()
        with tempfile.TemporaryDirectory() as tmp:
            net.RESOLV = Path(tmp) / 'resolv.conf'
            net.RESOLV.write_text('nameserver 1.1.1.1\n')
            wpa = mock.Mock(ifname='wlan0')
            wpa.status.return_value = {'wpa_state': 'DISCONNECTED'}
            with self.assertRaises(SystemExit) as stop:
                net.configure(wpa, '', '192.168.33.2', '')
            self.assertEqual(stop.exception.code, 'timeout')

            wpa.status.return_value = {'wpa_state': 'COMPLETED'}
            with mock.patch.object(net, 'apply_ip') as apply_mock:
                net.configure(wpa, '192.168.33.50/24', '192.168.33.2', '223.5.5.5')
            apply_mock.assert_called_once_with('wlan0', '192.168.33.50/24', '192.168.33.2', '223.5.5.5')

            with mock.patch.object(net.subprocess, 'run', return_value=mock.Mock(returncode=0)):
                net.disconnect(wpa)
            wpa.request.assert_called_with('REMOVE_NETWORK all')
            self.assertEqual(net.read_resolv(), [])


if __name__ == '__main__':
    unittest.main()
