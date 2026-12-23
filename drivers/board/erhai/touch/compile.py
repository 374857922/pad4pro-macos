#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the driver of the board's NT36536 touch and pen controller."""
from pathlib import Path
import runpy
import subprocess
import sys

here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
include = drivers['INCLUDE']
include.mkdir(parents=True, exist_ok=True)
common = drivers['DRIVERS'] / 'common/touch'
subprocess.run([sys.executable, common / 'board-header.py', drivers['BOARD']['TOML'], include / 'TouchBoard.h'], check=True)
drivers['compile_driver']('ErhaiTouch', [here / 'Nt36536.cpp', common / 'TouchScreen.cpp'], [include, common],
                          ['U:TARGET_OS_OSX', 'TARGET_OS_OSX=1'], here / 'ErhaiTouch.json')
