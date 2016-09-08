#include "fake_linux.h"
#include "fake_qemu.h"
#include "../goldfish_pipe_internal.h"

static void testPipeOpen(void) {
  struct file fs;
  struct platform_device pdev;
  do_qemu_inits();
  printf("QQQ: calling goldfish_pipe_probe.\n");
  goldfish_pipe_probe(&pdev);
  printf("QQQ: returned from goldfish_pipe_probe.\n");
  fs.private_data = 0;
  goldfish_pipe_open(/*inode*/ 0, &fs);
  assert(fs.private_data != 0);
}

int main(int argc, char* argv[]) {
  testPipeOpen();
  return 0;
}
