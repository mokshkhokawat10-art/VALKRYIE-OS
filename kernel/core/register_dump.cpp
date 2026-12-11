#include "core/register_dump.hpp"

#include "arch/x86/registers.hpp"
#include "core/log.hpp"

namespace valk::core {

void dump_registers(const arch::RegisterState& r) {
    log::ensure_line_start();
    log::print("  RIP=%016X  RSP=%016X  RBP=%016X\n", r.m_rip, r.m_rsp, r.m_rbp);
    log::print("  RAX=%016X  RBX=%016X  RCX=%016X\n", r.m_rax, r.m_rbx, r.m_rcx);
    log::print("  RDX=%016X  RSI=%016X  RDI=%016X\n", r.m_rdx, r.m_rsi, r.m_rdi);
    log::print("  R8 =%016X  R9 =%016X  R10=%016X\n", r.m_r8, r.m_r9, r.m_r10);
    log::print("  R11=%016X  R12=%016X  R13=%016X\n", r.m_r11, r.m_r12, r.m_r13);
    log::print("  R14=%016X  R15=%016X  RFLAGS=%016X\n", r.m_r14, r.m_r15, r.m_rflags);
    log::print("  CR0=%016X  CR2=%016X  CR3=%016X\n", r.m_cr0, r.m_cr2, r.m_cr3);
    log::print("  CR4=%016X  CS=%04X SS=%04X DS=%04X ES=%04X FS=%04X GS=%04X\n", r.m_cr4,
               r.m_cs, r.m_ss, r.m_ds, r.m_es, r.m_fs, r.m_gs);
}

}  // namespace valk::core
