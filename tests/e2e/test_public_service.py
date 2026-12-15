"""The public service probe never needs a password or a live test instance."""
import http.client
import io
import json
import ssl
import unittest
from unittest.mock import Mock, patch
from urllib.parse import quote

from check_public_service import CheckFailed, check, profile

HOST = "example.invalid"
ORIGIN = f"https://{HOST}:48743"
PIN = "A" * 43


def link(origin=ORIGIN):
    return f"zephpane://server?v=1&origin={quote(origin, safe='')}&pin={PIN}&mode=auto&node=home"


def payload(value, status=200):
    data = value if isinstance(value, bytes) else json.dumps(value).encode()
    response = Mock(status=status)
    response.read.side_effect = io.BytesIO(data).read
    return response


class PublicCheck(unittest.TestCase):
    def setUp(self):
        self.conn = Mock()
        self.conn.sock.getpeercert.return_value = {"notAfter": "Dec 20 21:03:53 2030 GMT"}
        self.start = patch.object(http.client, "HTTPSConnection", return_value=self.conn)
        self.open = self.start.start()
        self.addCleanup(self.start.stop)
        self.info = {"v": 1, "public_key": PIN, "origin": ORIGIN, "setup": False,
                     "time_proof": True, "remember_seconds": 2592000}

    def responses(self, info):
        self.conn.getresponse.side_effect = [payload({"v": 1, "ok": True}), payload(info)]

    def test_public_only(self):
        self.responses(self.info)
        result = check(link())
        self.assertEqual(result["maximum_login_days"], 30)
        self.assertTrue(result["instance_match"])
        self.assertNotIn(PIN, json.dumps(result))
        self.assertNotIn(HOST, json.dumps(result))
        self.assertEqual(self.open.call_args.args, (HOST, 48743))
        context = self.open.call_args.kwargs["context"]
        self.assertTrue(context.check_hostname)
        self.assertEqual(context.verify_mode, ssl.CERT_REQUIRED)
        self.assertEqual([request.args for request in self.conn.request.call_args_list],
                         [("GET", "/healthz"), ("GET", "/v1/info")])
        for request in self.conn.request.call_args_list:
            self.assertEqual(request.kwargs, {"headers": {"Accept": "application/json"}})
        self.conn.close.assert_called_once()

    def test_bad_link_never_connects(self):
        for origin in ("http://example.invalid", "https://user@example.invalid",
                       "https://example.invalid:443", "https://example.invalid:0",
                       "https://example.invalid:65000/", "https://example.invalid#",
                       "https://example.invalid?key=t", "https://[dead", "https://a\nb",
                       "https://example.invalid:90000"):
            with self.subTest(origin=origin), self.assertRaises(CheckFailed):
                check(link(origin))
        for value in (link() + "&password=test", link() + "&pin=" + PIN,
                      link().replace(PIN, "B" * 43), link().replace("auto", "direct")):
            with self.assertRaises(CheckFailed):
                check(value)
        self.open.assert_not_called()
        self.assertEqual(profile(link("https://[::1]"))[1:3], ("::1", 443))

    def test_no_redirect_or_oversize_response(self):
        for bad in (payload({"v": 1}, 302), payload({"v": 1}, 403),
                    payload(b"0" * 32769), payload({"v": 1, "ok": 1}),
                    payload(b"not-json"), payload({"v": True, "ok": True})):
            self.conn.reset_mock()
            self.conn.getresponse.side_effect = [bad]
            with self.assertRaises(CheckFailed):
                check(link())
            self.conn.request.assert_called_once()
            self.conn.close.assert_called_once()

    def test_instance_and_expiry(self):
        for delta in ({"setup": True}, {"origin": ORIGIN + "/foreign"},
                      {"public_key": "B" * 43}, {"time_proof": False},
                      {"remember_seconds": 2592001}, {"remember_seconds": True}):
            self.responses({**self.info, **delta})
            with self.assertRaises(CheckFailed):
                check(link())
        self.info.pop("remember_seconds")
        self.responses(self.info)
        self.assertEqual(check(link())["maximum_login_days"], 0)

    def test_transport_error_closes_session(self):
        self.conn.connect.side_effect = ssl.SSLCertVerificationError()
        with self.assertRaises(ssl.SSLCertVerificationError):
            check(link())
        self.conn.request.assert_not_called()
        self.conn.close.assert_called_once()


if __name__ == "__main__":
    unittest.main()
