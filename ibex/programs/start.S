# Exceptions jump to the start of the image, the reset to offset 0x80.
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
  li   t0, 0x20000004          # finished
  sw   zero, 0(t0)
1:
  j 1b
trap:
  li   t0, 0x20000008          # exception
  csrr t1, mcause
  sw   t1, 0(t0)
1:
  j 1b
