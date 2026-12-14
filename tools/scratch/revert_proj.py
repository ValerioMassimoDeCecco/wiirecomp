with open('include/gx_fifo.hpp', 'r') as f:
    content = f.read()

# Revert projType back to 1
new_content = content.replace('projType = 0; // 0=persp, 1=ortho', 'projType = 1; // 0=persp, 1=ortho')

with open('include/gx_fifo.hpp', 'w') as f:
    f.write(new_content)

print('Reverted projType to 1 (orthographic)')