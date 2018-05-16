ifeq ($(CONFIG_OF),y)
dtb-$(CONFIG_APPENDED_DTB_ARCH_X86_RANCHU) += x86_ranchu.dtb
dtb-$(CONFIG_APPENDED_DTB_ARCH_X86_64_RANCHU) += x86_64_ranchu.dtb
endif

dtstree	:= $(srctree)/$(src)

targets += dtbs dtbs_install
targets += $(dtb-y)
always		:= $(dtb-y)
clean-files	:= *.dtb
