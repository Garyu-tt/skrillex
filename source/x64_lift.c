  (uint8_t)decoded.source;
            }
            if (memory_bit_modify)
                decoded.operation = secondary == 0xb3 ? USIR_OP_IAND :
                                    secondary == 0xbb ? USIR_OP_IXOR :
                                                        USIR_OP_IOR;
            if (locked_add_exchange)
                decoded.operation = USIR_OP_IADD;
        }
    } else if (opcode >= 0xb0 && opcode <= 0xbf) {
        unsigned count = decoded.width / 8;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_MOV_IMMEDIATE;
        decoded.destination = (opcode & 7u) | rm_extension;
        if (byte_register_immediate)
            decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.immediate = read_le(code + position, count);
        position += count;
    } else if (multiply_immediate || multiply_register) {
        if (multiply_register) ++position; /* 0F AF */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const unsigned count = !multiply_immediate ? 0 : opcode == 0x6b ? 1 : 4;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        decoded.alu_uses_immediate = multiply_immediate;
        if ((modrm >> 6) != 3u) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.operation = USIR_OP_IMUL;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.data_register = (uint8_t)decoded.destination;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_read_only_alu = 1;
        } else {
            if (segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = multiply_immediate ? X64_MULTIPLY_IMMEDIATE : X64_MULTIPLY_REGISTER;
            decoded.source = (modrm & 7u) | rm_extension;
        }
        if (count) {
            if (size - position < count) return DECODE_INCOMPLETE;
            decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
            position += count;
        }
    } else if (bit_test_immediate) {
        ++position; /* 0F BA */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const unsigned extension = (modrm >> 3) & 7u;
        if ((modrm >> 6) != 3u) {
            if (!system_mode || extension < 4u)
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 1, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = extension != 4u;
            decoded.memory_access.is_read_modify_write = extension != 4u;
            decoded.memory_access.is_read_only_alu = extension == 4u;
            decoded.memory_access.is_ram_only = 1;
            decoded.memory_bit_immediate = 1;
            decoded.operation = extension == 5u ? USIR_OP_IOR :
                                extension == 7u ? USIR_OP_IXOR : USIR_OP_IAND;
        } else {
            if (extension != 4u && extension != 5u) return DECODE_UNSUPPORTED;
            decoded.kind = extension == 4u ? X64_BIT_TEST_IMMEDIATE : X64_BIT_TEST_SET_IMMEDIATE;
            decoded.source = (modrm & 7u) | rm_extension;
        }
        if (position == size) return DECODE_INCOMPLETE;
        /* Immediate offsets address a bit in the operand, never another qword. */
        decoded.immediate = code[position++] & (decoded.width - 1);
    } else if (bit_scan_forward || bit_scan_reverse) {
        ++position; /* 0F BC / 0F BD */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) != 3u) return DECODE_UNSUPPORTED;
        decoded.kind = bit_scan_reverse ? X64_BIT_SCAN_REVERSE : X64_BIT_SCAN_FORWARD;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        decoded.source = (modrm & 7u) | rm_extension;
    } else if (extend_accumulator) {
        decoded.kind = X64_MOV_EXTEND;
        decoded.source_width = decoded.width / 2;
        decoded.operation = USIR_OP_SIGN_EXTEND;
    } else if (sign_accumulator_pair) {
        decoded.kind = X64_SIGN_ACCUMULATOR_PAIR;
    } else if (opcode == 0x8d) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        if ((modrm >> 6) == 3u) return DECODE_UNSUPPORTED;
        if (!decode_memory_address(code, size, &position, modrm, rex,
                                   instruction_pc, 0, &decoded.memory_access))
            return DECODE_INCOMPLETE;
        decoded.kind = X64_LEA;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
    } else if ((opcode & 0xc7u) == 0x05u || sbb_accumulator || adc_accumulator || or_al || cmp_al) {
        unsigned group = (opcode >> 3) & 7u;
        decoded.operation = adc_accumulator ? USIR_OP_IADD : immediate_alu(group);
        if (decoded.operation == USIR_OP_INVALID) return DECODE_UNSUPPORTED;
        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_ALU_IMMEDIATE;
        decoded.compare_only = group == 7;
        if (sbb_accumulator) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        if (adc_accumulator) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (opcode == 0xa8 || opcode == 0xa9) {
        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_ALU_IMMEDIATE;
        decoded.operation = USIR_OP_IAND;
        decoded.compare_only = 1;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (opcode == 0xc0) {
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm & 0xf8u) != 0xe8u) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        decoded.kind = X64_SHIFT;
        decoded.width = 8;
        decoded.operation = USIR_OP_LSHR;
        decoded.destination = (modrm & 7u) | rm_extension;
        decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.immediate = code[position++] & 31u;
    } else if (opcode == 0xc1 || opcode == 0xd1 || opcode == 0xd3) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        const unsigned operation = (modrm & 0xf8u);
        decoded.destination = (modrm & 7u) | rm_extension;
        if (opcode == 0xc1 && (operation == 0xc0u || operation == 0xc8u)) {
            if (position == size) return DECODE_INCOMPLETE;
            decoded.kind = operation == 0xc0u ? X64_ROTATE_LEFT_IMMEDIATE : X64_ROTATE_RIGHT_IMMEDIATE;
            decoded.immediate = code[position++] & (decoded.width == 64 ? 63u : 31u);
            goto complete;
        }
        const int word_shr = system_mode && decoded.width == 16 &&
                             opcode == 0xc1 && (modrm >> 6) == 3u && operation == 0xe8u;
        const int word_sar_memory = system_mode && operand16 && !(rex & 8u) &&
                                    opcode == 0xd1 && (modrm >> 6) != 3u &&
                                    ((modrm >> 3) & 7u) == 7u &&
                                    segment == SKR_X64_ADDRESS_FLAT;
        if (word_sar_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.operation = USIR_OP_ASHR;
            decoded.immediate = 1;
            decoded.memory_sar_word = 1;
            decoded.memory_access.width = 2;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.memory_access.is_ram_only = 1;
            goto complete;
        }
        if ((operand16 && !word_shr) || (operation != 0xe0u && operation != 0xe8u && operation != 0xf8u))
            return DECODE_UNSUPPORTED;
        decoded.kind = X64_SHIFT;
        decoded.operation = operation == 0xe0u ? USIR_OP_SHL
                            : operation == 0xe8u ? USIR_OP_LSHR : USIR_OP_ASHR;
        if (opcode == 0xd3) {
            decoded.shift_from_cl = 1;
        } else if (opcode == 0xc1) {
            if (position == size) return DECODE_INCOMPLETE;
            decoded.immediate = code[position++] & (word_shr ? 31u : decoded.width - 1);
        } else {
            decoded.immediate = 1;
        }
    } else if (immediate_group || test_group) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned group = (modrm >> 3) & 7u;
        const int to_memory = (modrm >> 6) != 3u;
        const int byte_memory_or = opcode == 0x80 && group == 1 && to_memory;
        const int byte_and = opcode == 0x80 && group == 4;
        if (locked_dword_add_immediate && (!to_memory || group != 0)) return DECODE_UNSUPPORTED;
        if (locked_byte_immediate && !byte_memory_or && !(byte_and && to_memory))
            return DECODE_UNSUPPORTED;
        const int adc = immediate_group && group == 2 &&
            (system_mode || (opcode == 0x83 && decoded.width == 32));
        const int sbb = immediate_group && group == 3;
        const int byte_register_or_xor = opcode == 0x80 && (group == 1 || group == 6) && !to_memory;
        const int word_register_logical = opcode == 0x81 && (group == 1 || group == 4) &&
                                          !to_memory && decoded.width == 16;
        const int byte_memory_sub = opcode == 0x80 && group == 5 && to_memory;
        const int byte_memory_add_or_xor = opcode == 0x80 && (group == 0 || group == 6) && to_memory &&
                                           !operand16 && segment == SKR_X64_ADDRESS_FLAT;
        const int memory_and = opcode == 0x83 && group == 4 && to_memory && decoded.width >= 32;
        const int memory_or = opcode == 0x83 && group == 1 && to_memory && decoded.width >= 32;
        const int rmw_group = adc || sbb || byte_and || byte_memory_sub || byte_memory_or || byte_memory_add_or_xor ||
                              (opcode == 0x83 && (group == 0 || group == 5)) || memory_and || memory_or;
        if (!test_group && (to_memory || operand16 || opcode == 0x80) &&
            group != 7 && !rmw_group && !byte_register_or_xor && !word_register_logical)
            return DECODE_UNSUPPORTED;
        if (!to_memory && segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
        if (opcode == 0xf7 && group == 3 && !to_memory) {
            decoded.kind = X64_NEGATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.operation = USIR_OP_ISUB;
            goto complete;
        }
        if (opcode == 0xf7 && group == 2 && !to_memory && !operand16) {
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.operation = USIR_OP_IXOR;
            decoded.immediate = UINT64_MAX;
            decoded.integer_flags = X64_FLAGS_UNCHANGED;
            goto complete;
        }
        if (test_group && group != 0) return DECODE_UNSUPPORTED;
        decoded.operation = test_group ? USIR_OP_IAND : adc ? USIR_OP_IADD : immediate_alu(group);
        if (decoded.operation == USIR_OP_INVALID) return DECODE_UNSUPPORTED;
        if (adc) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        if (sbb) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        const unsigned count = opcode == 0x81 || opcode == 0xf7
            ? (decoded.width == 16 ? 2 : 4) : 1;
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = rmw_group;
            decoded.memory_access.is_read_modify_write = rmw_group;
            decoded.memory_access.is_read_only_alu = !rmw_group;
            decoded.alu_uses_immediate = 1;
        } else {
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (byte_operand)
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        decoded.compare_only = test_group || group == 7;
        position += count;
    } else if (opcode == 0xff) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        const unsigned group = (modrm >> 3) & 7u;
        if (group > 1) return DECODE_UNSUPPORTED;
        if ((modrm >> 6) != 3u) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.alu_uses_immediate = 1;
        } else {
            if (locked || segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
        }
        decoded.operation = group ? USIR_OP_ISUB : USIR_OP_IADD;
        decoded.immediate = 1;
        decoded.integer_flags = X64_FLAGS_PRESERVE_CARRY;
    } else if (opcode == 0xc6 || opcode == 0xc7) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        if (modrm & 0x38u) return DECODE_UNSUPPORTED;

        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        const int to_memory = (modrm >> 6) != 3u;
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
        } else if (segment != SKR_X64_ADDRESS_FLAT) {
            return DECODE_UNSUPPORTED;
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        uint64_t immediate = read_le(code + position, count);
        if (decoded.width == 64) immediate = sign_extend(immediate, 32);
        position += count;

        if (to_memory) {
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = 1;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_immediate_store = 1;
            decoded.memory_access.store_value = immediate;
        } else {
            decoded.kind = X64_MOV_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (byte_move) decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            decoded.immediate = immediate;
        }
    } else if (move ||
               (decoded.operation = register_alu(opcode)) != USIR_OP_INVALID) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned rm = (modrm & 7u) | rm_extension;
        unsigned reg = ((modrm >> 3) & 7u) | reg_extension;
        const unsigned reg_shift = byte_operand ? byte_register_shift(&reg, rex) : 0;
        if (sbb_modrm) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        if (adc_modrm) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        if ((modrm & 0xc0u) != 0xc0u) {
            if (cs_padding || (!move && !compare && !register_destination_alu && !register_source_rmw))
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.source = decoded.destination = reg;
            decoded.source_shift = decoded.destination_shift = reg_shift;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = !compare && (opcode & 2u) == 0;
            decoded.memory_access.is_read_modify_write = (uint8_t)register_source_rmw;
            decoded.memory_access.is_read_only_alu = (uint8_t)(compare || register_destination_alu);
            decoded.memory_access.data_register = (uint8_t)reg;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.register_shift = (uint8_t)reg_shift;
            decoded.alu_memory_source = (opcode & 2u) != 0;
            decoded.compare_only = (unsigned)compare;
        } else if (locked || segment != SKR_X64_ADDRESS_FLAT || word_memory_alu) {
            return DECODE_UNSUPPORTED;
        } else {
            const unsigned rm_shift = byte_operand ? byte_register_shift(&rm, rex) : 0;
            decoded.kind = move ? X64_MOV_REGISTER : X64_ALU_REGISTER;
            decoded.destination = opcode & 2u ? reg : rm;
            decoded.source = opcode & 2u ? rm : reg;
            decoded.destination_shift = opcode & 2u ? reg_shift : rm_shift;
            decoded.source_shift = opcode & 2u ? rm_shift : reg_shift;
            decoded.compare_only = (unsigned)compare;
        }
    } else if (setcc) {
        ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        decoded.condition = secondary & 15u;
        if ((modrm >> 6) == 3u) {
            decoded.kind = X64_SETCC;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.conditional_set = 1;
            decoded.memory_access.width = 1;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_ram_only = 1;
        }
    } else if (prefetch_t0) {
        /* PREFETCHT0 m8 is an ignorable locality hint. Consume its
         * addressing bytes without translating or touching guest memory. */
        ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm & 0x38u) != 0x08u || (modrm >> 6) == 3u || (rex & 4u))
            return DECODE_UNSUPPORTED;
        SkrX64MemoryAccess ignored = {0};
        if (!decode_memory_address(code, size, &position, modrm, rex,
                                   instruction_pc, 0, &ignored))
            return DECODE_INCOMPLETE;
        decoded.kind = X64_NOP;
    } else if (cmov || long_nop || extend_move) {
        if (opcode == 0x0f) ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const int to_memory = (modrm >> 6) != 3u;
        if (long_nop && (modrm & 0x38u)) return DECODE_UNSUPPORTED;
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex, instruction_pc,
                                       0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
        } else if (segment != SKR_X64_ADDRESS_FLAT) {
            return DECODE_UNSUPPORTED;
        }
        if (extend_move) {
            decoded.source_width = movsxd ? (decoded.width == 64 ? 32 : decoded.width)
                                          : (secondary & 1u) ? 16 : 8;
            const int widens = decoded.source_width < decoded.width;
            if (!widens && !movsxd) return DECODE_UNSUPPORTED;
            decoded.kind = to_memory ? X64_MEMORY : widens ? X64_MOV_EXTEND : X64_MOV_REGISTER;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
            decoded.operation = movzx ? USIR_OP_ZERO_EXTEND : USIR_OP_SIGN_EXTEND;
            if (to_memory) {
                decoded.memory_access.width = (uint8_t)(decoded.source_width / 8);
                if (widens) {
                    decoded.memory_access.load_register_width = (uint8_t)(decoded.width / 8);
                    decoded.memory_access.load_sign_extend = !movzx;
                }
                decoded.memory_access.data_register = (uint8_t)decoded.destination;
                decoded.memory_access.segment = (uint8_t)segment;
            } else {
                decoded.source = (modrm & 7u) | rm_extension;
                if (decoded.source_width == 8)
                    decoded.source_shift = byte_register_shift(&decoded.source, rex);
            }
        } else if (cmov) {
            decoded.kind = to_memory ? X64_MEMORY : X64_CMOV;
            decoded.conditional_move = 1;
            decoded.condition = secondary & 15u;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
            decoded.source = (modrm & 7u) | rm_extension;
            if (to_memory) {
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_read_only_alu = 1;
                decoded.memory_access.segment = (uint8_t)segment;
            }
        }
    } else if (!rex && (opcode == 0xe9 || opcode == 0xeb || opcode == 0x0f ||
                       (opcode & 0xf0u) == 0x70u)) {
        unsigned count = 1;
        if (opcode == 0xe9 || opcode == 0xeb) {
            decoded.kind = X64_JMP;
            count = opcode == 0xe9 ? 4 : 1;
        } else {
            decoded.kind = X64_JCC;
            if (opcode == 0x0f) {
                if (position == size) return DECODE_INCOMPLETE;
                if ((code[position] & 0xf0u) != 0x80u) return DECODE_UNSUPPORTED;
                opcode = code[position++];
                count = 4;
            }
            decoded.condition = opcode & 15u;
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (!rex && (opcode == 0xfc || opcode == 0xfd)) {
        decoded.kind = X64_SET_DIRECTION;
        decoded.immediate = opcode == 0xfd;
    } else if (!rex && (opcode == 0x90 || opcode == 0xc3)) {
        decoded.kind = opcode == 0xc3 ? X64_RETURN : X64_NOP;
    } else {
        return DECODE_UNSUPPORTED;
    }
complete:
    decoded.length = position;
    *out = decoded;
    return DECODE_SUPPORTED;
}

static UsirValue constant(UsirProgram *program, unsigned width, uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, usir_type_integer(width),
                           NULL, 0, value, 0);
}

static UsirValue read_register(UsirProgram *program, unsigned width,
                               unsigned index) {
    return usir_emit_value(program, USIR_OP_GET_REGISTER,
                           usir_type_integer(width), NULL, 0, 0, index);
}

static int set_register(UsirProgram *program, unsigned index, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_REGISTER,
                                    &value, 1, 0, index) == USIR_STATUS_OK;
}

static UsirValue read_move_register(UsirProgram *program, unsigned width,
                                    unsigned index, unsigned shift) {
    if (width >= 32) return read_register(program, width, index);
    return usir_emit_value(program, USIR_OP_GET_REGISTER_SLICE, usir_type_integer(width),
                           NULL, 0, shift, index);
}

static int write_move_register(UsirProgram *program, unsigned width, unsigned index,
                               unsigned shift, UsirValue value) {
    if (width >= 32) return set_register(program, index, value);
    return value && usir_emit_effect(program, USIR_OP_SET_REGISTER_SLICE,
                                     &value, 1, shift, index) == USIR_STATUS_OK;
}

static int set_flag(UsirProgram *program, UsirFlag flag, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_FLAG,
                                    &value, 1, 0, (uint32_t)flag) == USIR_STATUS_OK;
}

static UsirValue binary(UsirProgram *program, UsirOpcode operation,
                        unsigned width, UsirValue left, UsirValue right) {
    UsirValue inputs[] = {left, right};
    return usir_emit_value(program, operation, usir_type_integer(width),
                           inputs, 2, 0, 0);
}

uint64_t skr_x64_memory_address(const SkrX64MemoryAccess *access,
                                const UsirMachine *machine) {
    uint64_t address = access->displacement;
    if (access->base_register != SKR_X64_NO_ADDRESS_REGISTER)
        address += machine->registers[access->base_register];
    if (access->index_register != SKR_X64_NO_ADDRESS_REGISTER)
        address += machine->registers[access->index_register] << access->scale_shift;
    if (access->is_bit_string) {
        const unsigned bits = access->width * 8u;
        const unsigned shift = bits == 16 ? 4 : bits == 32 ? 5 : 6;
        const uint64_t bit_offset = sign_extend(
            machine->registers[access->data_register] & (UINT64_MAX >> (64 - bits)), bits);
        const uint64_t sign_fill = UINT64_C(0) - (bit_offset >> 63);
        /* Signed floor division by operand bits, then scale by operand bytes. */
        const uint64_t word_index = (bit_offset >> shift) | (sign_fill << (64 - shift));
        address += word_index * access->width;
    }
    return address;
}

static UsirValue emit_effective_address(UsirProgram *program,
                                        const SkrX64MemoryAccess *access, unsigned width) {
    UsirValue sum = 0;
    if (access->base_register != SKR_X64_NO_ADDRESS_REGISTER) {
        sum = read_register(program, width, access->base_register);
        if (!sum) return 0;
    }
    if (access->index_register != SKR_X64_NO_ADDRESS_REGISTER) {
        UsirValue index = access->base_register == access->index_register
                              ? sum : read_register(program, width, access->index_register);
        if (!index) return 0;
        for (unsigned shift = 0; shift < access->scale_shift; ++shift) {
            index = binary(program, USIR_OP_IADD, width, index, index);
            if (!index) return 0;
        }
        sum = sum ? binary(program, USIR_OP_IADD, width, sum, index) : index;
        if (!sum) return 0;
    }
    if (sum && !access->displacement) return sum;
    uint64_t offset = width == 32 ? (uint32_t)access->displacement : access->displacement;
    UsirValue displacement = constant(program, width, offset);
    if (!displacement) return 0;
    return sum ? binary(program, USIR_OP_IADD, width, sum, displacement)
               : displacement;
}

static UsirValue emit_integer_alu(UsirProgram *program, unsigned width,
                                 UsirOpcode operation, IntegerFlags flags,
                                 UsirValue left, UsirValue right);

static int set_common_flags(UsirProgram *program, unsigned width, UsirValue value,
                            UsirValue condition);

static int lift_conditional_move(UsirProgram *program, const DecodedInstruction *instruction,
                                 UsirValue source);

static int lift_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue source);

static UsirValue emit_setcc_value(UsirProgram *program, unsigned condition);

static int lift_extend_move(UsirProgram *program, const DecodedInstruction *instruction,
                            UsirValue source) {
    if (!source) return 0;
    UsirValue value = usir_emit_value(program, instruction->operation,
                                      usir_type_integer(instruction->width), &source, 1, 0, 0);
    return write_move_register(program, instruction->width, instruction->destination, 0, value);
}

static int lift_compare_exchange(UsirProgram *program, UsirValue address,
                                 UsirValue prior, unsigned width, unsigned source_register) {
    const UsirType operand_type = usir_type_integer(width);
    const UsirType i64 = usir_type_integer(64);
    const UsirValue accumulator = read_register(program, width, 0);
    const UsirValue source = read_register(program, width, source_register);
    if (!source || !emit_integer_alu(program, width, USIR_OP_ISUB, X64_FLAGS_ALU,
                                      accumulator, prior))
        return 0;
    const UsirValue matched = binary(program, USIR_OP_ICMP_EQ, 1, accumulator, prior);
    const UsirValue memory_choice[] = {matched, source, prior};
    const UsirValue store[] = {
        address, usir_emit_value(program, USIR_OP_SELECT, operand_type, memory_choice, 3, 0, 0)
    };
    /* A match preserves all of RAX. Only a mismatch writes EAX or RAX. */
    const UsirValue full_accumulator = width == 64 ? accumulator : read_register(program, 64, 0);
    const UsirValue observed = width == 64 ? prior
        : usir_emit_value(program, USIR_OP_ZERO_EXTEND, i64, &prior, 1, 0, 0);
    const UsirValue accumulator_choice[] = {matched, full_accumulator, observed};
    const UsirValue next_accumulator =
        usir_emit_value(program, USIR_OP_SELECT, i64, accumulator_choice, 3, 0, 0);
    /* A failed comparison also writes the checked destination. */
    return store[1] && next_accumulator &&
           usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK &&
           set_register(program, 0, next_accumulator);
}

static int emit_bit_test_flags(UsirProgram *program, UsirValue bit) {
    if (!set_flag(program, USIR_FLAG_CARRY, bit)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_OVERFLOW, USIR_FLAG_SIGN, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    return 1;
}

static int lift_memory_bit_test(UsirProgram *program, UsirValue address,
                                UsirValue prior, const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const UsirOpcode operation = instruction->operation;
    const unsigned width = access->width * 8u;
    UsirValue mask;
    if (instruction->memory_bit_immediate) {
        mask = constant(program, width, UINT64_C(1) << instruction->immediate);
    } else {
        const UsirValue index = read_move_register(program, width, access->data_register, 0);
        const UsirValue shift = binary(program, USIR_OP_IAND, width, index, constant(program, width, width - 1));
        if (width == 16) {
            /* The native emitter supports i16 logic/select, but variable shifts
               only at i32/i64. Build the one-hot i16 mask with a select tree. */
            UsirValue candidates[16];
            for (unsigned bit = 0; bit < 16; ++bit)
                candidates[bit] = constant(program, 16, UINT64_C(1) << bit);
            for (unsigned level = 0; level < 4; ++level) {
                const UsirValue flag = constant(program, 16, UINT64_C(1) << level);
                const UsirValue selected_bit = binary(program, USIR_OP_IAND, 16, shift, flag);
                const UsirValue choose_high = binary(program, USIR_OP_ICMP_EQ, 1, selected_bit, flag);
                const unsigned count = 16u >> (level + 1);
                for (unsigned i = 0; i < count; ++i) {
                    const UsirValue inputs[] = {choose_high, candidates[2*i+1], candidates[2*i]};
                    candidates[i] = usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(16),
                                                    inputs, 3, 0, 0);
                }
            }
            mask = candidates[0];
        } else {
            mask = binary(program, USIR_OP_SHL, width, constant(program, width, 1), shift);
        }
    }
    const UsirValue selected = binary(program, USIR_OP_IAND, width, prior, mask);
    const UsirValue old_bit = binary(program, USIR_OP_ICMP_EQ, 1, selected, mask);
    if (!emit_bit_test_flags(program, old_bit)) return 0;
    if (!access->is_store) return 1;
    /* BTR clears the selected bit; BTC toggles it. */
    UsirValue operand = mask;
    if (operation == USIR_OP_IAND)
        operand = binary(program, USIR_OP_IXOR, width, mask,
                         constant(program, width, UINT64_MAX >> (64 - width)));
    const UsirValue value = binary(program, operation, width, prior, operand);
    const UsirValue store[] = {address, value};
    return value && usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK;
}

static int lift_memory_sar_word(UsirProgram *program, UsirValue address, UsirValue prior) {
    /* The AArch64 stateful emitter shifts i32/i64, not i16. Use a saved,
       restored scratch GPR to narrow the signed i32 result back to i16. */
    const UsirValue saved_scratch = read_register(program, 64, 15);
    const UsirValue signed_prior = usir_emit_value(
        program, USIR_OP_SIGN_EXTEND, usir_type_integer(32), &prior, 1, 0, 0);
    const UsirValue shifted32 = binary(
        program, USIR_OP_ASHR, 32, signed_prior, constant(program, 32, 1));
    if (!saved_scratch || !signed_prior || !shifted32 ||
        !set_register(program, 15, shifted32))
        return 0;
    const UsirValue shifted = read_move_register(program, 16, 15, 0);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT,
                                            usir_type_integer(1), &prior, 1, 0, 0);
    const UsirValue overflow = constant(program, 1, 0);
    if (!shifted || !carry || !overflow ||
        !set_flag(program, USIR_FLAG_CARRY, carry) ||
        !set_flag(program, USIR_FLAG_OVERFLOW, overflow) ||
        !set_common_flags(program, 16, shifted, 0))
        return 0;
    if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                         USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    const UsirValue store[] = {address, shifted};
    if (usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) != USIR_STATUS_OK)
        return 0;
    return set_register(program, 15, saved_scratch);
}

static int lift_memory(UsirProgram *program, const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const unsigned width = instruction->width;
    /* The dispatcher projects a checked FS/GS or bit-string operand to offset zero. */
    UsirValue address = access->segment == SKR_X64_ADDRESS_FLAT && !access->is_bit_string
                            ? emit_effective_address(program, access, 64) : constant(program, 64, 0);
    if (!address) return 0;
    UsirValue prior = 0;
    if (!access->is_store || access->is_read_modify_write) {
        prior = usir_emit_value(
            program, USIR_OP_LOAD, usir_type_integer(access->width * 8u),
            &address, 1, 0, 0);
        if (instruction->memory_sar_word)
            return lift_memory_sar_word(program, address, prior);
        if (instruction->compare_exchange)
            return lift_compare_exchange(program, address, prior, width, instruction->source);
        if (access->is_bit_string || instruction->memory_bit_immediate)
            return lift_memory_bit_test(program, address, prior, instruction);
        if (access->load_register_width) return lift_extend_move(program, instruction, prior);
        if (access->is_read_only_alu && instruction->conditional_move)
            return lift_conditional_move(program, instruction, prior);
        if (access->is_read_only_alu) {
            if (instruction->operation == USIR_OP_IMUL) return lift_multiply(program, instruction, prior);
            UsirValue other = instruction->alu_uses_immediate
                ? constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)))
                : read_move_register(program, width, instruction->source, instruction->source_shift);
            UsirValue left = instruction->alu_memory_source ? other : prior;
            UsirValue right = instruction->alu_memory_source ? prior : other;
            UsirValue value = emit_integer_alu(program, width, instruction->operation,
                                              instruction->integer_flags, left, right);
            return value && (instruction->compare_only ||
                             write_move_register(program, width, instruction->destination,
                                                 instruction->destination_shift, value));
        }
        if (!access->is_store)
            return write_move_register(program, width, instruction->destination,
                                       instruction->destination_shift, prior);
    }
    UsirValue value;
    if (instruction->conditional_set)
        value = emit_setcc_value(program, instruction->condition);
    else if (instruction->alu_uses_immediate)
        value = constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)));
    else if (access->is_immediate_store)
        value = constant(program, width, access->store_value);
    else
        value = read_move_register(program, width, instruction->source, instruction->source_shift);
    if (access->is_read_modify_write)
        value = emit_integer_alu(program, width, instruction->operation,
                                 instruction->integer_flags, prior, value);
    UsirValue inputs[] = {address, value};
    return value && usir_emit_effect(program, USIR_OP_STORE, inputs, 2, 0, 0) == USIR_STATUS_OK &&
           (!instruction->add_exchange || write_move_register(program, width, instruction->source, 0, prior));
}

static UsirValue read_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_value(program, USIR_OP_GET_FLAG, usir_type_integer(1),
                           NULL, 0, 0, (uint32_t)flag);
}

static UsirValue branch_condition(UsirProgram *program, unsigned condition) {
    UsirValue value;
    UsirValue other;
    /* Each odd x86 condition code negates the preceding even condition. */
    switch (condition >> 1) {
    case 0: value = read_flag(program, USIR_FLAG_OVERFLOW); break;
    case 1: value = read_flag(program, USIR_FLAG_CARRY); break;
    case 2: value = read_flag(program, USIR_FLAG_ZERO); break;
    case 3:
        value = read_flag(program, USIR_FLAG_CARRY);
        other = read_flag(program, USIR_FLAG_ZERO);
        value = binary(program, USIR_OP_IOR, 1, value, other);
        break;
    case 4: value = read_flag(program, USIR_FLAG_SIGN); break;
    case 5: value = read_flag(program, USIR_FLAG_PARITY); break;
    default:
        value = read_flag(program, USIR_FLAG_SIGN);
        other = read_flag(program, USIR_FLAG_OVERFLOW);
        value = binary(program, USIR_OP_IXOR, 1, value, other);
        if (condition >= 14) {
            other = read_flag(program, USIR_FLAG_ZERO);
            value = binary(program, USIR_OP_IOR, 1, value, other);
        }
        break;
    }
    if (value && (condition & 1u)) {
        UsirValue one = constant(program, 1, 1);
        if (!one) return 0;
        value = binary(program, USIR_OP_IXOR, 1, value, one);
    }
    return value;
}

static int lift_conditional_move(UsirProgram *program, const DecodedInstruction *instruction,
                                 UsirValue source) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination;
    UsirValue inputs[] = {branch_condition(program, instruction->condition), source,
                          read_move_register(program, width, dest, 0)};
    UsirValue selected = usir_emit_value(program, USIR_OP_SELECT,
                                         usir_type_integer(width), inputs, 3, 0, 0);
    return write_move_register(program, width, dest, 0, selected);
}

static UsirValue emit_setcc_value(UsirProgram *program, unsigned condition) {
    const UsirValue inputs[] = {branch_condition(program, condition),
                                 constant(program, 8, 1), constant(program, 8, 0)};
    return usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(8), inputs, 3, 0, 0);
}

static int lift_setcc(UsirProgram *program, const DecodedInstruction *instruction) {
    UsirValue selected = emit_setcc_value(program, instruction->condition);
    return write_move_register(program, 8, instruction->destination,
                               instruction->destination_shift, selected);
}

static int set_flag_when(UsirProgram *program, UsirValue condition, UsirFlag flag, UsirValue value) {
    if (!condition) return set_flag(program, flag, value);
    UsirValue inputs[] = {condition, value};
    return usir_emit_effect(program, USIR_OP_SET_FLAG_IF, inputs, 2, 0, flag) == USIR_STATUS_OK;
}

static int set_common_flags(UsirProgram *program, unsigned width, UsirValue value,
                            UsirValue condition) {
    UsirType i1 = usir_type_integer(1);
    UsirValue zero = constant(program, width, 0);
    if (!zero) return 0;
    UsirValue zf = binary(program, USIR_OP_ICMP_EQ, 1, value, zero);
    UsirValue sf = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                   &value, 1, width - 1, 0);
    UsirValue pf = usir_emit_value(program, USIR_OP_PARITY8, i1, &value, 1, 0, 0);
    return set_flag_when(program, condition, USIR_FLAG_ZERO, zf) &&
           set_flag_when(program, condition, USIR_FLAG_SIGN, sf) &&
           set_flag_when(program, condition, USIR_FLAG_PARITY, pf);
}

static UsirValue emit_integer_alu(UsirProgram *program, unsigned width,
                                 UsirOpcode operation, IntegerFlags flags,
                                 UsirValue left, UsirValue right) {
    if (!left || !right) return 0;
    const UsirValue ordinary = binary(program, operation, width, left, right);
    UsirValue value = ordinary;
    if (flags == X64_FLAGS_UNCHANGED) return value;
    UsirValue carry_in = 0;
    if (flags == X64_FLAGS_ADD_CARRY || flags == X64_FLAGS_SUBTRACT_BORROW) {
        carry_in = read_flag(program, USIR_FLAG_CARRY);
        const UsirValue one = constant(program, width, 1);
        const UsirValue adjusted = binary(program, operation, width, ordinary, one);
        const UsirValue inputs[] = {carry_in, adjusted, ordinary};
        value = usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(width), inputs, 3, 0, 0);
    }
    if (!value || !set_common_flags(program, width, value, 0)) return 0;

    if (operation == USIR_OP_IADD || operation == USIR_OP_ISUB) {
        UsirType i1 = usir_type_integer(1);
        const UsirValue inputs[] = {left, right, value};
        if (flags != X64_FLAGS_PRESERVE_CARRY) {
            const UsirValue carry_inputs[] = {left, right, ordinary};
            UsirValue cf = operation == USIR_OP_IADD
                               ? usir_emit_value(program, USIR_OP_CARRY_ADD, i1, carry_inputs, 3, 0, 0)
                               : binary(program, USIR_OP_ICMP_ULT, 1, left, right);
            if (carry_in) {
                /* The extra step wraps at all ones for ADC, or at zero for SBB. */
                const int add = flags == X64_FLAGS_ADD_CARRY;
                const UsirValue boundary = add ? constant(program, width, UINT64_MAX >> (64 - width)) : right;
                const UsirValue equal = binary(program, USIR_OP_ICMP_EQ, 1, add ? ordinary : left, boundary);
                const UsirValue extra = binary(program, USIR_OP_IAND, 1, carry_in, equal);
                cf = binary(program, USIR_OP_IOR, 1, cf, extra);
            }
            if (!set_flag(program, USIR_FLAG_CARRY, cf)) return 0;
        }
        UsirOpcode overflow = operation == USIR_OP_IADD
                                  ? USIR_OP_OVERFLOW_ADD : USIR_OP_OVERFLOW_SUB;
        UsirValue of = usir_emit_value(program, overflow, i1, inputs, 3, 0, 0);
        UsirValue af = usir_emit_value(program, USIR_OP_AUX_CARRY, i1, inputs, 3, 0, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, of) ||
            !set_flag(program, USIR_FLAG_AUXILIARY, af))
            return 0;
    } else {
        UsirValue zero = constant(program, 1, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, zero) ||
            !set_flag(program, USIR_FLAG_OVERFLOW, zero) ||
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
            return 0;
    }
    return value;
}

static int lift_alu(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination;
    UsirValue left = read_move_register(program, width, dest, instruction->destination_shift);
    UsirValue right;
    if (instruction->kind == X64_NEGATE) {
        right = left;
        left = constant(program, width, 0);
    } else if (instruction->kind == X64_ALU_IMMEDIATE) {
        right = constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)));
    } else {
        right = instruction->source == dest && instruction->source_shift == instruction->destination_shift
            ? left : read_move_register(program, width, instruction->source, instruction->source_shift);
    }
    UsirValue value = emit_integer_alu(program, width, instruction->operation,
                                       instruction->integer_flags, left, right);
    return value && (instruction->compare_only ||
                     write_move_register(program, width, dest, instruction->destination_shift, value));
}

static UsirValue multiply_immediate_overflow(UsirProgram *program, unsigned width,
                                              UsirValue source, uint64_t multiplier) {
    if (!multiplier) return constant(program, 1, 0);
    const uint64_t sign = UINT64_C(1) << (width - 1);
    const uint64_t max = sign - 1;
    const int negative = (multiplier >> 63) != 0;
    const uint64_t magnitude = negative ? 0 - multiplier : multiplier;
    const uint64_t lower_magnitude = (negative ? max : sign) / magnitude;
    uint64_t upper = (negative ? sign : max) / magnitude;
    if (upper > max) upper = max;
    /* Bias signed operands into unsigned order. Only sources in this range fit. */
    const UsirValue biased = binary(program, USIR_OP_IXOR, width, source,
                                   constant(program, width, sign));
    const UsirValue below = binary(program, USIR_OP_ICMP_ULT, 1, biased,
                                  constant(program, width, sign - lower_magnitude));
    const UsirValue above = binary(program, USIR_OP_ICMP_ULT, 1,
                                  constant(program, width, sign + upper), biased);
    return binary(program, USIR_OP_IOR, 1, below, above);
}

static UsirValue multiply_qword_high(UsirProgram *program, UsirValue left, UsirValue right) {
    const UsirValue split = constant(program, 64, 32);
    const UsirValue mask = constant(program, 64, UINT32_MAX);
    const UsirValue left_high = binary(program, USIR_OP_ASHR, 64, left, split);
    const UsirValue right_high = binary(program, USIR_OP_ASHR, 64, right, split);
    const UsirValue left_low = binary(program, USIR_OP_IAND, 64, left, mask);
    const UsirValue right_low = binary(program, USIR_OP_IAND, 64, right, mask);

    /* Each signed high half times an unsigned low half fits i64 even after
       adding an unsigned 32-bit carry. Recover each carry with a signed shift. */
    const UsirValue low_product = binary(program, USIR_OP_IMUL, 64, left_low, right_low);
    const UsirValue low_carry = binary(program, USIR_OP_LSHR, 64, low_product, split);
    const UsirValue left_cross = binary(program, USIR_OP_IMUL, 64, left_high, right_low);
    const UsirValue left_sum = binary(program, USIR_OP_IADD, 64, left_cross, low_carry);
    const UsirValue left_carry = binary(program, USIR_OP_ASHR, 64, left_sum, split);
    const UsirValue left_remainder = binary(program, USIR_OP_IAND, 64, left_sum, mask);
    const UsirValue right_cross = binary(program, USIR_OP_IMUL, 64, left_low, right_high);
    const UsirValue right_sum = binary(program, USIR_OP_IADD, 64, right_cross, left_remainder);
    const UsirValue right_carry = binary(program, USIR_OP_ASHR, 64, right_sum, split);
    const UsirValue carries = binary(program, USIR_OP_IADD, 64, left_carry, right_carry);
    const UsirValue high_product = binary(program, USIR_OP_IMUL, 64, left_high, right_high);
    return binary(program, USIR_OP_IADD, 64, high_product, carries);
}

static UsirValue multiply_register_overflow(UsirProgram *program, unsigned width,
                                            UsirValue left, UsirValue right, UsirValue product) {
    UsirValue full_or_high;
    UsirValue sign_extension;
    if (width == 32) {
        const UsirType i64 = usir_type_integer(64);
        const UsirValue wide_left = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &left, 1, 0, 0);
        const UsirValue wide_right = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &right, 1, 0, 0);
        full_or_high = binary(program, USIR_OP_IMUL, 64, wide_left, wide_right);
        sign_extension = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &product, 1, 0, 0);
    } else {
        full_or_high = multiply_qword_high(program, left, right);
        sign_extension = binary(program, USIR_OP_ASHR, 64, product, constant(program, 64, 63));
    }
    const UsirValue fits = binary(program, USIR_OP_ICMP_EQ, 1, full_or_high, sign_extension);
    return binary(program, USIR_OP_IXOR, 1, fits, constant(program, 1, 1));
}

static int lift_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue source) {
    const unsigned width = instruction->width;
    const int immediate = instruction->alu_uses_immediate;
    const int same_register = instruction->kind == X64_MULTIPLY_REGISTER &&
                              instruction->destination == instruction->source;
    const UsirValue factor = immediate
        ? constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)))
        : same_register ? source : read_register(program, width, instruction->destination);
    const UsirValue value = binary(program, USIR_OP_IMUL, width, source, factor);
    if (!value) return 0;
    const UsirValue overflow = immediate
        ? multiply_immediate_overflow(program, width, source, instruction->immediate)
        : multiply_register_overflow(program, width, source, factor, value);
    if (!set_flag(program, USIR_FLAG_CARRY, overflow) ||
        !set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_SIGN, USIR_FLAG_ZERO, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    return set_register(program, instruction->destination, value);
}

static int lift_bit_test_register(UsirProgram *program,
                                  const DecodedInstruction *instruction) {
    const UsirValue source = read_register(program, 64, instruction->source);
    const UsirValue index = read_register(program, 64, instruction->destination);
    const UsirValue shift = binary(program, USIR_OP_IAND, 64, index,
                                   constant(program, 64, 63));
    const UsirValue mask = binary(program, USIR_OP_SHL, 64,
                                  constant(program, 64, 1), shift);
    const UsirValue selected = binary(program, USIR_OP_IAND, 64, source, mask);
    const UsirValue bit = binary(program, USIR_OP_ICMP_EQ, 1, selected, mask);
    return bit && emit_bit_test_flags(program, bit);
}

static int lift_bit_test_immediate(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned reg = instruction->source;
    UsirValue source = read_move_register(program, width, reg, 0);
    if (!source) return 0;
    UsirValue bit = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                    &source, 1, instruction->immediate, 0);
    if (!emit_bit_test_flags(program, bit)) return 0;
    if (instruction->kind == X64_BIT_TEST_SET_IMMEDIATE) {
        UsirValue mask = constant(program, width, UINT64_C(1) << instruction->immediate);
        UsirValue value = binary(program, USIR_OP_IOR, width, source, mask);
        return write_move_register(program, width, reg, 0, value);
    }
    return 1;
}

static int lift_bit_scan(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const int reverse = instruction->kind == X64_BIT_SCAN_REVERSE;
    const unsigned dest = instruction->destination;
    const UsirType i64 = usir_type_integer(64);
    const UsirValue zero = constant(program, 64, 0);
    const UsirValue prior = read_register(program, 64, dest);
    UsirValue candidates = instruction->source == dest ? prior
        : read_register(program, 64, instruction->source);
    if (width < 64)
        candidates = binary(program, USIR_OP_IAND, 64, candidates,
                            constant(program, 64, UINT64_MAX >> (64 - width)));
    const UsirValue source_zero = binary(program, USIR_OP_ICMP_EQ, 1, candidates, zero);
    UsirValue index = zero;
    /* BSF prefers the low half; BSR prefers the high half whenever it is nonempty. */
    for (unsigned step = width / 2; step; step /= 2) {
        const UsirValue distance = constant(program, 64, step);
        const UsirValue shifted = binary(program, USIR_OP_LSHR, 64, candidates, distance);
        UsirValue skip;
        if (reverse) {
            skip = binary(program, USIR_OP_ICMP_ULT, 1, zero, shifted);
        } else {
            const UsirValue mask = constant(program, 64, (UINT64_C(1) << step) - 1);
            const UsirValue lower = binary(program, USIR_OP_IAND, 64, candidates, mask);
            skip = binary(program, USIR_OP_ICMP_EQ, 1, lower, zero);
        }
        const UsirValue candidates_choice[] = {skip, shifted, candidates};
        const UsirValue distance_choice[] = {skip, distance, zero};
        candidates = usir_emit_value(program, USIR_OP_SELECT, i64, candidates_choice, 3, 0, 0);
        const UsirValue increment = usir_emit_value(program, USIR_OP_SELECT, i64, distance_choice, 3, 0, 0);
        index = binary(program, USIR_OP_IOR, 64, index, increment);
    }

    if (!set_flag(program, USIR_FLAG_ZERO, source_zero)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_CARRY, USIR_FLAG_OVERFLOW, USIR_FLAG_SIGN, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    if (width == 16) {
        const UsirValue upper = binary(program, USIR_OP_IAND, 64, prior,
                                       constant(program, 64, ~UINT64_C(0xffff)));
        index = binary(program, USIR_OP_IOR, 64, upper, index);
    }
    /* On zero input, keep the full destination as our deterministic undefined value. */
    const UsirValue result_choice[] = {source_zero, prior, index};
    return set_register(program, dest,
                        usir_emit_value(program, USIR_OP_SELECT, i64, result_choice, 3, 0, 0));
}

static UsirValue shift_overflow_at_one(UsirProgram *program, const DecodedInstruction *instruction,
                                       UsirValue old, UsirValue shifted, UsirValue carry) {
    if (instruction->operation == USIR_OP_ASHR) return constant(program, 1, 0);
    const int left = instruction->operation == USIR_OP_SHL;
    UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                     left ? &shifted : &old, 1, instruction->width - 1, 0);
    return left ? binary(program, USIR_OP_IXOR, 1, sign, carry) : sign;
}

static int lift_shift_cl(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue old) {
    const unsigned width = instruction->width;
    const int left = instruction->operation == USIR_OP_SHL;
    const UsirType i1 = usir_type_integer(1);
    const UsirValue zero = constant(program, width, 0);
    const UsirValue one = constant(program, width, 1);
    const UsirValue mask = constant(program, width, width - 1);
    const UsirValue count = binary(program, USIR_OP_IAND, width, read_register(program, width, 1), mask);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, zero, count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, one);
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, one, count);
    const UsirValue shifted = binary(program, instruction->operation, width, old, count);
    if (!nonzero || !single || !multiple || !shifted ||
        !set_common_flags(program, width, shifted, nonzero)) return 0;

    /* Mask the carry's auxiliary shift too, so count zero never faults. */
    const UsirValue displacement = binary(program, USIR_OP_ISUB, width,
                                          left ? zero : count, left ? count : one);
    const UsirValue carry_distance = binary(program, USIR_OP_IAND, width, displacement, mask);
    const UsirValue carry_source = binary(program, USIR_OP_LSHR, width, old, carry_distance);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                           &carry_source, 1, 0, 0);
    const UsirValue overflow = shift_overflow_at_one(program, instruction, old, shifted, carry);
    return set_flag_when(program, nonzero, USIR_FLAG_CARRY, carry) &&
           set_flag_when(program, single, USIR_FLAG_OVERFLOW, overflow) &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &multiple, 1,
                            0, USIR_FLAG_OVERFLOW) == USIR_STATUS_OK &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &nonzero, 1,
                            0, USIR_FLAG_AUXILIARY) == USIR_STATUS_OK &&
           set_register(program, instruction->destination, shifted);
}

static int lift_shift_right_narrow(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned count = (unsigned)instruction->immediate;
    if (!count) return 1;
    const unsigned lane = instruction->destination_shift;
    const unsigned dest = instruction->destination;
    const unsigned width = instruction->width;
    const uint64_t lane_mask = ((UINT64_C(1) << width) - 1u) << lane;
    const UsirValue old = read_register(program, 64, dest);
    const UsirValue source = binary(program, USIR_OP_IAND, 64, old, constant(program, 64, lane_mask));
    const UsirValue shifted = binary(program, USIR_OP_LSHR, 64, source, constant(program, 64, lane + count));
    /* A nonzero logical right shift leaves the sign bit of the lane clear. */
    if (!shifted || !set_common_flags(program, 64, shifted, 0) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    const UsirType i1 = usir_type_integer(1);
    if (count < width) {
        const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, lane + count - 1, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, carry)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_CARRY) != USIR_STATUS_OK) {
        return 0;
    }
    if (count == 1) {
        const UsirValue overflow = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, lane + width - 1, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    const UsirValue neighbors = binary(program, USIR_OP_IAND, 64, old, constant(program, 64, ~lane_mask));
    const UsirValue value = lane ? binary(program, USIR_OP_SHL, 64, shifted, constant(program, 64, lane)) : shifted;
    return set_register(program, dest, binary(program, USIR_OP_IOR, 64, neighbors, value));
}

static int lift_shift(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    if (width == 8 || width == 16) return lift_shift_right_narrow(program, instruction);
    const unsigned dest = instruction->destination;
    const unsigned count = (unsigned)instruction->immediate;
    const UsirValue old = read_register(program, width, dest);
    if (instruction->shift_from_cl) return old && lift_shift_cl(program, instruction, old);
    if (!old || !count) return set_register(program, dest, old);

    const UsirValue amount = constant(program, width, count);
    if (!amount) return 0;
    const int left = instruction->operation == USIR_OP_SHL;
    const UsirValue shifted = binary(program, instruction->operation, width, old, amount);
    if (!shifted || !set_common_flags(program, width, shifted, 0)) return 0;
    const UsirType i1 = usir_type_integer(1);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                           &old, 1, left ? width - count : count - 1, 0);
    if (!set_flag(program, USIR_FLAG_CARRY, carry) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                         USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    if (count == 1) {
        const UsirValue overflow = shift_overflow_at_one(program, instruction, old, shifted, carry);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    return set_register(program, dest, shifted);
}

static int lift_rotate_immediate(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const int rightward = instruction->kind == X64_ROTATE_RIGHT_IMMEDIATE;
    const unsigned value_width = width == 16 ? 64 : width;
    const unsigned dest = instruction->destination;
    const unsigned count = (unsigned)instruction->immediate;
    const UsirValue old = read_register(program, value_width, dest);
    if (!old) return 0;
    if (!count) return width != 32 || set_register(program, dest, old);

    /* A full word rotation retains the operand and still updates CF. */
    const unsigned distance = count & (width - 1);
    const UsirType i1 = usir_type_integer(1);
    const unsigned carry_bit = rightward ? (distance + width - 1) & (width - 1)
                                         : (width - distance) & (width - 1);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, carry_bit, 0);
    if (!set_flag(program, USIR_FLAG_CARRY, carry)) return 0;
    if (count == 1) {
        const unsigned sign_bit = rightward ? width - 1 : width - 2;
        const UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, sign_bit, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, binary(program, USIR_OP_IXOR, 1, sign, carry)))
            return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    if (!distance) return 1;

    const UsirValue word_mask = width == 16 ? constant(program, value_width, UINT64_C(0xffff)) : 0;
    const UsirValue source = width == 16 ? binary(program, USIR_OP_IAND, value_width, old, word_mask) : old;
    const unsigned left_distance = rightward ? width - distance : distance;
    const UsirValue left = binary(program, USIR_OP_SHL, value_width, source,
                                   constant(program, value_width, left_distance));
    const UsirValue right = binary(program, USIR_OP_LSHR, value_width, source,
                                    constant(program, value_width, width - left_distance));
    UsirValue value = binary(program, USIR_OP_IOR, value_width, left, right);
    if (width == 16) {
        const UsirValue upper = binary(program, USIR_OP_IAND, value_width, old,
                                      constant(program, value_width, ~UINT64_C(0xffff)));
        const UsirValue word = binary(program, USIR_OP_IAND, value_width, value, word_mask);
        value = binary(program, USIR_OP_IOR, value_width, upper, word);
    }
    return set_register(program, dest, value);
}

static int lift_register_effect(UsirProgram *program,
                                const DecodedInstruction *instruction) {
    switch (instruction->kind) {
    case X64_MOV_IMMEDIATE:
        return write_move_register(program, instruction->width, instruction->destination,
                                   instruction->destination_shift,
                                   constant(program, instruction->width, instruction->immediate));
    case X64_MOV_REGISTER:
        return write_move_register(program, instruction->width, instruction->destination,
                                   instruction->destination_shift,
                                   read_move_register(program, instruction->width, instruction->source,
                                                      instruction->source_shift));
    case X64_MOV_EXTEND:
        return lift_extend_move(program, instruction,
                                read_move_register(program, instruction->source_width,
                                                   instruction->source, instruction->source_shift));
    case X64_CMOV:
        return lift_conditional_move(program, instruction,
                                     read_move_register(program, instruction->width,
                                                        instruction->source, 0));
    case X64_SETCC:
        return lift_setcc(program, instruction);
    case X64_LEA:
        return set_register(program, instruction->destination,
                            emit_effective_address(program, &instruction->memory_access,
                                                   instruction->width));
    case X64_ALU_REGISTER:
    case X64_ALU_IMMEDIATE:
    case X64_NEGATE:
        return lift_alu(program, instruction);
    case X64_MULTIPLY_IMMEDIATE:
    case X64_MULTIPLY_REGISTER:
        return lift_multiply(program, instruction,
                             read_register(program, instruction->width, instruction->source));
    case X64_BIT_TEST_REGISTER:
        return lift_bit_test_register(program, instruction);
    case X64_BIT_TEST_IMMEDIATE:
    case X64_BIT_TEST_SET_IMMEDIATE:
        return lift_bit_test_immediate(program, instruction);
    case X64_BIT_SCAN_FORWARD:
    case X64_BIT_SCAN_REVERSE:
        return lift_bit_scan(program, instruction);
    case X64_SIGN_ACCUMULATOR_PAIR: {
        const unsigned width = instruction->width;
        UsirValue source = read_move_register(program, width, 0, 0);
        if (!source) return 0;
        UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                        &source, 1, width - 1, 0);
        UsirValue ones = constant(program, width, UINT64_MAX >> (64 - width));
        UsirValue zero = constant(program, width, 0);
        if (!sign || !ones || !zero) return 0;
        UsirValue inputs[] = {sign, ones, zero};
        UsirValue value = usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(width),
                                         inputs, 3, 0, 0);
        return write_move_register(program, width, 2, 0, value);
    }
    case X64_SHIFT:
        return lift_shift(program, instruction);
    case X64_ROTATE_LEFT_IMMEDIATE:
    case X64_ROTATE_RIGHT_IMMEDIATE:
        return lift_rotate_immediate(program, instruction);
    case X64_SET_DIRECTION:
        return set_flag(program, USIR_FLAG_DIRECTION,
                        constant(program, 1, instruction->immediate));
    default:
        return 1;
    }
}

typedef enum LiftProfile {
    X64_FLAT,
    X64_SYSTEM
} LiftProfile;

static UsirStatus lift_block_limit(const uint8_t *code, size_t code_size,
                                   uint64_t guest_pc, size_t instruction_limit,
                                   LiftProfile profile, UsirProgram *program,
                                   SkrX64LiftResult *result) {
    SkrX64LiftResult local_result;
    if (!result) result = &local_result;
    *result = (SkrX64LiftResult){.fallthrough_pc = guest_pc, .branch_pc = guest_pc};
    if (program) usir_program_reset(program);
    if (!code || !code_size || !program || !instruction_limit ||
        instruction_limit > SKR_X64_MAX_BLOCK_INSTRUCTIONS) {
        result->status = USIR_STATUS_INVALID_PROGRAM;
        return result->status;
    }

    size_t position = 0;
    UsirValue condition = 0;
    while (position < code_size && result->instruction_count < instruction_limit) {
        result->stop_offset = position;
        result->stop_opcode = code[position];
        DecodedInstruction instruction;
        DecodeStatus decoded = decode(code + position, code_size - position,
                                      guest_pc + (uint64_t)position, profile != X64_FLAT,
                                      &instruction);
        if (decoded != DECODE_SUPPORTED ||
            (profile == X64_SYSTEM && instruction.kind == X64_RETURN)) {
            result->needs_more = decoded == DECODE_INCOMPLETE;
            result->end = SKR_X64_LIFT_UNSUPPORTED;
            if (!result->instruction_count) {
                result->status = USIR_STATUS_UNSUPPORTED;
                return result->status;
            }
            break;
        }
        if (instruction.kind == X64_MEMORY && result->instruction_count) {
            /* Publish the prefix independently of a possibly faulting operand. */
            result->end = SKR_X64_LIFT_MEMORY_BOUNDARY;
            break;
        }
        position += instruction.length;
        ++result->instruction_count;
        result->fallthrough_pc = guest_pc + (uint64_t)position;
        result->branch_pc = result->fallthrough_pc;
        if (instruction.kind == X64_MEMORY) {
            if (!lift_memory(program, &instruction)) goto emit_failed;
            result->end = SKR_X64_LIFT_MEMORY_INSTRUCTION;
            result->memory_access = instruction.memory_access;
            break;
        }
        if (instruction.kind == X64_JMP || instruction.kind == X64_JCC ||
            instruction.kind == X64_RETURN) {
            if (instruction.kind == X64_JCC) {
                result->end = SKR_X64_LIFT_CONDITIONAL_BRANCH;
                condition = branch_condition(program, instruction.condition);
                if (!condition) goto emit_failed;
            } else {
                result->end = instruction.kind == X64_JMP
                                  ? SKR_X64_LIFT_DIRECT_BRANCH : SKR_X64_LIFT_RETURN;
            }
            result->branch_pc += instruction.immediate;
            break;
        }
        if (!lift_register_effect(program, &instruction)) goto emit_failed;
    }

    if (result->end == SKR_X64_LIFT_INPUT_END) {
        result->stop_offset = position;
        result->stop_opcode = position < code_size ? code[position] : 0;
        if (position < code_size) result->end = SKR_X64_LIFT_INSTRUCTION_LIMIT;
    }
    result->bytes_consumed = position;
    UsirValue address = constant(program, 64, result->branch_pc);
    if (!address) goto emit_failed;
    UsirStatus status;
    if (condition) {
        UsirValue fallthrough = constant(program, 64, result->fallthrough_pc);
        if (!fallthrough) goto emit_failed;
        UsirValue inputs[] = {condition, address, fallthrough};
        status = usir_emit_effect(program, USIR_OP_DISPATCH_IF, inputs, 3, 0, 0);
    } else {
        status = usir_emit_effect(program, USIR_OP_DISPATCH, &address, 1, 0, 0);
    }
    if (status != USIR_STATUS_OK) goto emit_failed;
    return USIR_STATUS_OK;

emit_failed:
    result->status = program->status;
    usir_program_reset(program);
    result->bytes_consumed = 0;
    result->instruction_count = 0;
    result->memory_access.width = 0;
    return result->status;
}

UsirStatus skr_x64_lift_block_limit(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program, SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit,
                            X64_FLAT, program, result);
}

UsirStatus skr_x64_lift_system_block(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program,
                                    SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit, X64_SYSTEM, program, result);
}

UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result) {
    return skr_x64_lift_block_limit(code, code_size, guest_pc,
                                   SKR_X64_MAX_BLOCK_INSTRUCTIONS, program, result);
}
