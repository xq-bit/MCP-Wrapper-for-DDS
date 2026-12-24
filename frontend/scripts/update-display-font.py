"""Refresh the bundled OFL display font; Python standard library only.

Run from any directory. Google Fonts supplies a WOFF2 subset of the static
display headings and navigation labels plus printable ASCII. The application itself
never contacts Google Fonts. Rerun after introducing new display headings.
"""
from pathlib import Path
import re
from urllib.parse import urlencode
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "public" / "fonts"
OUT.mkdir(parents=True, exist_ok=True)
source = "".join(path.read_text(encoding="utf-8") for path in (ROOT / "src").rglob("*.vue"))
headings = re.findall(r'<KineticText\b[^>]*\btext="([^"{}]+)"', source)
headings += re.findall(r'<h2[^>]*>([^<{}]+)</h2>', source)
headings += re.findall(r"label:\s*'([^']+)'", source)
chars = "".join(sorted(set(re.findall(r"[\u3000-\u303f\u3400-\u9fff\uff00-\uffef]", "".join(headings)))))
chars += "".join(chr(code) for code in range(32, 127))
url = "https://fonts.googleapis.com/css2?" + urlencode({
    "family": "Noto Serif SC:wght@400..600", "display": "swap", "text": chars,
})
request = Request(url, headers={"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36"})
css = urlopen(request, timeout=60).read().decode()
font_url = re.search(r"url\((https://[^)]+)\)", css).group(1)
font = urlopen(font_url, timeout=60).read()
if font[:4] != b"wOF2":
    raise RuntimeError(f"Expected WOFF2; received {font[:4]!r}; CSS: {css[:200]}")
license_url = "https://raw.githubusercontent.com/google/fonts/main/ofl/notoserifsc/OFL.txt"
license_text = urlopen(license_url, timeout=60).read()
(OUT / "noto-serif-sc-display.woff2").write_bytes(font)
(OUT / "OFL-NotoSerifSC.txt").write_bytes(license_text)
print(f"Bundled {len(chars)} characters in {len(font):,} bytes; OFL license saved.")
