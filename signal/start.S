# Exceptions jump to the start of the image, the reset to offset 0x80.
# On an exception the program gives up: flashing lamps, no heartbeat.
  .section .init, "ax"
  .option norvc
  .globl _start
vectors:
  j trap
  .org vectors + 0x7c          # internal interrupt: integrity error on a load
  j trap
  .org vectors + 0x80
_start:
  la   sp, _stack
  call main
trap:
  li   t0, 0x20000000
  li   t1, 8
  sw   t1, 0(t0)
1:
  j 1b
