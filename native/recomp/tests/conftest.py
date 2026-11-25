import sys
from pathlib import Path

# `native` is a namespace package; tests run from the repository root with
# `python3 -m pytest native/recomp/tests`.
ROOT = Path(__file__).resolve().parents[3]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
