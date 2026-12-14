#!/usr/bin/env python
import re

with open('include/gx_fifo.hpp', 'r') as f:
    content = f.read()

# Find viewport-related content
matches = re.findall(r'.{0,100}viewport.{0,100}', content, re.IGNORECASE)
for m in matches[:20]:
    print(m)
    print('---')

# Also find VIewport reg
matches2 = re.findall(r'.{0,100}(0x30|0x31|DISPLAY).{0,100}', content)
for m in matches2[:20]:
    print(m)
    print('---')
