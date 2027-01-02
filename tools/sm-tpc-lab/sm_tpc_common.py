import re


BDF_PATTERN = re.compile(
    r"(?:(?P<segment>[0-9a-fA-F]{1,8}):)?"
    r"(?P<bus>[0-9a-fA-F]{1,2}):(?P<device>[0-9a-fA-F]{1,2})\."
    r"(?P<function>[0-7])"
)


def normalize_bdf(value: str) -> str:
    match = BDF_PATTERN.fullmatch(value.strip())
    if not match:
        raise ValueError(f"invalid PCI BDF: {value}")
    segment = int(match.group("segment") or "0", 16)
    bus = int(match.group("bus"), 16)
    device = int(match.group("device"), 16)
    function = int(match.group("function"), 16)
    if segment > 0xFFFF or bus > 0xFF or device > 0x1F:
        raise ValueError(f"PCI BDF is out of range: {value}")
    return f"{segment:04x}:{bus:02x}:{device:02x}.{function:x}"
