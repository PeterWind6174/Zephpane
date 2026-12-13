"""Validate selected ICE routes without including addresses in reports."""

import re

_TYPE = r"(?:host|srflx|prflx|relay)"
_PAIR = re.compile(rf"{_TYPE}(?:\+{_TYPE})?/(?:tcp|udp|tls)")


def valid_route(code):
    return _PAIR.fullmatch(code) is not None


def _same_address(a, b, candidate):
    if a == b and not a.startswith("redacted-ip.invalid:"):
        return True
    # A remote peer-reflexive address can be redacted by WebRTC. The
    # reverse endpoint must still have exactly the same observed port.
    if candidate != "prflx":
        return False
    for hidden, actual in ((a, b), (b, a)):
        port = re.fullmatch(r"redacted-ip\.invalid:(\d{1,5})", hidden)
        if (port and 0 < int(port[1]) <= 65535 and
                actual.endswith(":" + port[1]) and not actual.startswith("redacted-ip.invalid:")):
            return True
    return False


def trial_routes(mac, host):
    """Check independent endpoint evidence, including changes after pairing."""
    client = re.findall(r'\bICE "(\S+) (\S+) -> ([^"\s]+)"', mac)
    server = re.findall(r"^ICE (\S+) (\S+) -> (\S+)\s*$", host, re.M)
    if not client or not server:
        raise ValueError("missing ICE pair")
    for code, _, _ in client + server:
        if not valid_route(code):
            raise ValueError("invalid ICE pair")
    # Require a fully matched, unredacted pair for this livePreparation
    # session. The last reported path may differ from this initial proof.
    def match(view, remote, exact=False):
        route, local, far = view
        candidates, transport = route.split("/")
        kinds = candidates.split("+")
        reverse = "+".join(reversed(kinds)) + "/" + transport
        if remote[0] != reverse:
            return False
        if exact:
            return (local == remote[2] and far == remote[1] and
                    "redacted-ip.invalid" not in local + far)
        return (_same_address(local, remote[2], kinds[0]) and
                _same_address(far, remote[1], kinds[-1]))

    if not any(match(a, b, exact=True) for a in client for b in server):
        raise ValueError("unverified ICE pair")
    if not match(client[-1], server[-1]):
        raise ValueError("mismatched final ICE pair")
    return [item[0] for item in client]
