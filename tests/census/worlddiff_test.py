import os
import runpy
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(REPO, "tools", "worlddiff", "test_worlddiff.py")
os.environ["NOLA_INV"] = os.path.join(REPO, "data", "invariants.tsv")

sys.argv = [TOOL] + sys.argv[1:]
runpy.run_path(TOOL, run_name="__main__")
