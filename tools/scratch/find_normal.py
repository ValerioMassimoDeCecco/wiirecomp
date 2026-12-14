import subprocess
result = subprocess.run(
    ['powershell', '-Command', 
     'Select-String -Path "include/gx_fifo.hpp" -Pattern "NormalMatrix|normal.*matrix|dot.*normal" | ForEach-Object { "$($_.LineNumber): $($_.Line.Trim())" }'],
    capture_output=True, text=True, cwd=r'C:\Users\Valerio\Desktop\wiirecomp')
print(result.stdout)
if result.stderr:
    print("STDERR:", result.stderr)
