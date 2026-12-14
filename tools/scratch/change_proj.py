with open('include/gx_fifo.hpp', 'r') as f:
    content = f.read()

# Replace projType = 1 with projType = 0
new_content = content.replace('projType = 1; // 0=persp, 1=ortho', 'projType = 0; // 0=persp, 1=ortho')

with open('include/gx_fifo.hpp', 'w') as f:
    f.write(new_content)

print('Changed projType to 0 (perspective)')