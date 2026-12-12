from find_all_functions import parse_dol
import struct

choices = parse_dol('boot(1).dol')

# Let's run the exact signature matcher from libogc_resolver.hpp
# to see what matched and at what addresses in choices
with open('include/libogc_signatures.hpp', 'r') as f:
    sig_content = f.read()

# Let's inspect using test_res.cpp or a small C++ runner, or compile wiirecomp
