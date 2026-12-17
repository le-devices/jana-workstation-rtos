# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Complete Integrated Development Environment for JANA RTOS Workstation.
@req HLR-IDE-001, HLR-IDE-002, HLR-IDE-003, HLR-IDE-004
@llr LLR-IDE-001, LLR-IDE-002, LLR-IDE-003, LLR-IDE-004, LLR-IDE-005, LLR-IDE-006, LLR-IDE-007, LLR-IDE-008
"""

from __future__ import annotations

import pathlib

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
IDE_ROOT = pathlib.Path(__file__).resolve().parent
CERT_ROOT = REPO_ROOT / "certification"
BUILD_DIR = REPO_ROOT / "build"
IDE_BUILD_DIR = BUILD_DIR / "ide"
