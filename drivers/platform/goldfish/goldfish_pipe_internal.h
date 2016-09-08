#ifndef _GOLDFISH_PIPE_INTERNAL_H_
#define _GOLDFISH_PIPE_INTERNAL_H_ 1

#ifdef TEST_ENVIRONMENT
#include "test/fake_linux.h"
#else
#include <linux/platform_device.h>
#include <linux/fs.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern int goldfish_pipe_probe(struct platform_device* pdev);
extern int goldfish_pipe_open(struct inode* inode, struct file* file);

#ifdef __cplusplus
}
#endif

#endif  // _GOLDFISH_PIPE_INTERNAL_H_
