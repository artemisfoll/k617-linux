#!/usr/bin/env python3
"""Gera gui_html.h a partir de gui.html (rodar antes de compilar)."""
import os, sys
here = os.path.dirname(os.path.abspath(__file__))
data = open(os.path.join(here, 'gui.html'), 'rb').read()
lines = ['/* gerado por embed_html.py a partir de gui.html */',
         'static const unsigned char gui_html[] = {']
for i in range(0, len(data), 16):
    lines.append('  ' + ', '.join('0x%02x' % b for b in data[i:i + 16]) + ',')
lines.append('};')
lines.append('static const size_t gui_html_len = %d;' % len(data))
open(os.path.join(here, 'gui_html.h'), 'w').write('\n'.join(lines) + '\n')
print('gui_html.h: %d bytes' % len(data))
