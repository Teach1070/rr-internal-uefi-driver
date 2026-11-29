@echo -off
for %i in fs0 fs1 fs2 fs3 fs4 fs5
  if exist %i:\memory.efi then
    load %i:\memory.efi
  endif
endfor
exit
