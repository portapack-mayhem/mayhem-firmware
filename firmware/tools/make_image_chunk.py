#!/usr/bin/env python3

#
# Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
#
# This file is part of PortaPack.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2, or (at your option)
# any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; see the file COPYING.  If not, write to
# the Free Software Foundation, Inc., 51 Franklin Street,
# Boston, MA 02110-1301, USA.
#

import sys
import struct

usage_message = """
PortaPack image chunk writer

Usage:
  <command> [--raw] <input_binary> <four-character tag> <output_tagged_binary>
  <command> <output_terminator_binary>
"""

LZ4_FRAME_MAGIC = b"\x04\x22\x4d\x18"


def read_image(path):
	with open(path, 'rb') as f:
		return f.read()


def write_image(data, path):
	with open(path, 'wb') as f:
		f.write(data)


def extract_lz4_block(frame):
	if len(frame) < 11 or frame[:4] != LZ4_FRAME_MAGIC:
		sys.exit("error: input is not an LZ4 frame")
	flg = frame[4]
	has_block_checksum = bool(flg & 0x10)
	has_content_size = bool(flg & 0x08)
	has_dict_id = bool(flg & 0x01)
	hdr_len = 4 + 2 + (8 if has_content_size else 0) + (4 if has_dict_id else 0) + 1
	if len(frame) < hdr_len + 8:
		sys.exit("error: truncated LZ4 frame header")
	block_hdr = struct.unpack_from('<I', frame, hdr_len)[0]
	if block_hdr & 0x80000000:
		sys.exit("error: LZ4 frame contains an uncompressed block")
	block_size = block_hdr & 0x7FFFFFFF
	block_start = hdr_len + 4
	block_end = block_start + block_size
	end_mark_off = block_end + (4 if has_block_checksum else 0)
	if len(frame) < end_mark_off + 4:
		sys.exit("error: truncated LZ4 block")
	end_mark = struct.unpack_from('<I', frame, end_mark_off)[0]
	if end_mark != 0:
		sys.exit("error: multi-block LZ4 frame is not supported")
	return frame[block_start:block_end]


args = sys.argv[1:]
raw_mode = False
if args and args[0] == "--raw":
	raw_mode = True
	args = args[1:]

if len(args) == 3:
	input_image = read_image(args[0])
	tag = tuple(map(ord, args[1]))
	if len(tag) != 4:
		sys.exit("error: tag must be exactly 4 characters")
	output_path = args[2]

	payload = input_image if raw_mode else extract_lz4_block(input_image)
	data_size = len(payload)
	pad_len = (4 - (data_size & 3)) & 3
	padded_length = data_size + pad_len

	output_image = bytearray()
	output_image += struct.pack('<4BII', tag[0], tag[1], tag[2], tag[3], padded_length, data_size)
	output_image += payload
	if pad_len:
		output_image += b'\x00' * pad_len
	write_image(output_image, output_path)

elif len(args) == 1 and not raw_mode:
	output_path = args[0]
	null_image = struct.pack('<4BI', 0, 0, 0, 0, 0)
	write_image(null_image, output_path)

else:
	print(usage_message)
	sys.exit(-1)
