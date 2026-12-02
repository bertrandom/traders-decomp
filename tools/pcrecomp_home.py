"""Where the pcrecomp toolkit lives, for the tools in this directory.

PCRECOMP_HOME (or PCRECOMP) if set; otherwise the submodule vendor/pcrecomp
(`git submodule update --init`); otherwise a sibling checkout ../pcrecomp.
"""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
URL = "https://github.com/sp00nznet/pcrecomp"


def pcrecomp_home():
    env = os.environ.get("PCRECOMP_HOME") or os.environ.get("PCRECOMP")
    cands = [env] if env else []
    cands += [os.path.join(ROOT, "vendor", "pcrecomp"),
              os.path.join(ROOT, "..", "pcrecomp")]
    for c in cands:
        if c and os.path.isdir(os.path.join(c, "tools", "disasm")):
            return os.path.abspath(c)
    raise SystemExit(
        "cannot find the pcrecomp toolkit. Run `git submodule update --init`,\n"
        "or set PCRECOMP_HOME to a checkout of\n  " + URL + "\n"
        "(looked in: " + ", ".join(cands) + ")")
