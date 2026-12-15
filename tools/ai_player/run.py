# Written by NFG.
"""Runs the AI Player from any Python, including the repo's portable one, which ignores the current folder."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ai_player.__main__ import main  # noqa: E402

sys.exit(main())
