#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate no-op VK_PRINT_*/VK_LOG_* macros for the command logger.

The legacy trampoline generator logs every struct parameter by calling a
per-type printer.  Mesa 27's registry contains many types those printers do
not know about, so DXVM compiles the logging hooks out and emits no-op macros
for every Vulkan type instead."""

import argparse
import xml.etree.ElementTree as ET

ap = argparse.ArgumentParser()
ap.add_argument('--xml', required=True)
ap.add_argument('--out', required=True)
args = ap.parse_args()

root = ET.parse(args.xml).getroot()
names = set()
for ty in root.findall('./types/type'):
    name = ty.get('name')
    if name:
        names.add(name)
for ty in root.findall('./types/type'):
    for req in ty.findall('./require/type'):
        if req.get('name'):
            names.add(req.get('name'))

with open(args.out, 'w', encoding='utf-8') as f:
    f.write('/* Generated from gen_print_stubs.py -- do not edit. */\n')
    f.write('#pragma once\n')
    for name in sorted(names):
        if not name.startswith('Vk'):
            continue
        f.write(f'#define VK_PRINT_{name}(...) ((void)0)\n')
        f.write(f'#define VK_LOG_{name}(...) ((void)0)\n')
