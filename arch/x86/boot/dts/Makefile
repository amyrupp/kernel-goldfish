ifeq ($(CONFIG_USE_OF),y)
dtb-y += ranchu.dtb
endif

dtstree	:= $(srctree)/$(src)

targets += dtbs dtbs_install
targets += $(dtb-y)
always		:= $(dtb-y)
clean-files	:= *.dtb
