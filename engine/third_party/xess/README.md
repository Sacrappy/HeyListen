Intel XeSS SDK public headers (MIT, see the SPDX lines in each header), from https://github.com/intel/xess
(commit de0fb9c), as vendored in nitramvi/lichii-arc externals/xess. Only the headers are here: Intel's runtime
(libxess.dll, Intel Simplified Software License) is never shipped; gpu/vk/vk_xess.cpp loads it at run time with RX_VK_XESS=1.
