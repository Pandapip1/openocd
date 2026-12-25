# SPDX-License-Identifier: GPL-2.0-or-later

adapter driver dummy
jtag newtap tap cpu -irlen 5
target create bl702 testee -chain-position tap.cpu
flash bank bl702.flash bflb_isp 0x23000000 0 0 0 bl702 sim:bl702

namespace eval bflb_isp_sim {
	proc flash_byte {addr} {
		return [expr {($addr ^ ($addr >> 8) ^ ($addr >> 16) ^ 0xa5) & 0xff}]
	}

	proc flash_word {offset} {
		set w 0
		for {set i 3} {$i >= 0} {incr i -1} {
			set w [expr {($w << 8) | [flash_byte [expr {$offset + $i}]]}]
		}
		return [format %08x $w]
	}

	namespace export flash_byte flash_word
}
