set pagination off
set breakpoint pending on
break cuDeviceGetAttribute if $esi==116
commands
silent
set *(int*)$rdi=1
return (int)0
continue
end
run 1
