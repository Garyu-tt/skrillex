"""Source policy for the isolated profile14 A57 cache/MMU experiment."""
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class LinuxDirectCacheMmuSourceTest(unittest.TestCase):
    def setUp(self):
        self.header = (ROOT / "tools/exoboot/linux_direct_cache_mmu.h").read_text()
        self.cache = (ROOT / "tools/exoboot/linux_direct_cache_mmu.c").read_text()
        self.runtime = (ROOT / "tools/exoboot/linux_direct_runtime.c").read_text()
        self.entry = (ROOT / "tools/exoboot/linux_direct_runtime.S").read_text()

    def test_exact_a57_el3_control_values_and_descriptors(self):
        self.assertIn("UINT64_C(0x80803519)", self.cache)
        self.assertIn("UINT64_C(0x30c51835)", self.cache)
        self.assertIn("A57_EL3_MAIR_WBWA_NC UINT64_C(0x44ff)", self.cache)
        self.assertIn("A57_MIDR_IMPLEMENTER_PART_MASK UINT64_C(0xff00fff0)",
                      self.cache)
        self.assertIn("A57_MIDR_IMPLEMENTER_PART UINT64_C(0x4100d070)",
                      self.cache)
        self.assertIn("A57_CPUECTLR_SMPEN (UINT64_C(1) << 6)", self.cache)
        self.assertIn("SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR UINT64_C(0x741)",
                      self.header)
        self.assertIn("SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA UINT64_C(0x743)",
                      self.header)
        self.assertIn("SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC UINT64_C(0x747)",
                      self.header)
        self.assertIn("SKR_LD_CACHE_MMU_BLOCK_XN (UINT64_C(1) << 54)",
                      self.header)
        self.assertNotIn("UINT64_C(3) << 53", self.header)

    def test_smpen_precedes_icache_tlb_and_mmu_enable(self):
        prepare = self.cache.index("msr S3_1_C15_C2_1")
        smpen_readback = self.cache.index(
            "mrs %0, S3_1_C15_C2_1", prepare)
        icache = self.cache.index("ic iallu", smpen_readback)
        tlbi = self.cache.index("tlbi alle3", icache)
        mair = self.cache.index("msr mair_el3", tlbi)
        ttbr = self.cache.index("msr ttbr0_el3", mair)
        sctlr = self.cache.index("msr sctlr_el3", ttbr)
        sctlr_readback = self.cache.index("mrs %0, sctlr_el3", sctlr)
        self.assertLess(prepare, smpen_readback)
        self.assertLess(smpen_readback, icache)
        self.assertLess(icache, tlbi)
        self.assertLess(tlbi, mair)
        self.assertLess(mair, ttbr)
        self.assertLess(ttbr, sctlr)
        self.assertLess(sctlr, sctlr_readback)

    def test_no_pre_enable_data_cache_maintenance(self):
        self.assertNotIn("dc cvac", self.cache.lower())
        clean = self.runtime.split("static void clean_data_cache", 1)[1].split(
            "static void publish_report", 1)[0]
        v3 = clean.split("#ifdef SKR_LINUX_DIRECT_CACHE_MMU", 1)[1].split(
            "#else", 1)[0]
        legacy = clean.split("#else", 1)[1].split("#endif", 1)[0]
        self.assertIn("barrier();", v3)
        self.assertNotIn("dc cvac", v3)
        self.assertIn("dc cvac", legacy)
        terminal = self.entry.split("runtime_terminal_stop:", 1)[1]
        v3_terminal = terminal.split(
            "#ifdef SKR_LINUX_DIRECT_CACHE_MMU", 1)[1].split("#else", 1)[0]
        self.assertNotIn("dc cvac", v3_terminal)
        self.assertIn("Normal Non-cacheable", v3_terminal)

    def test_mailbox_stop_page_is_the_only_noncached_runtime_page(self):
        for text in ("uint64_t l3_runtime[SKR_LD_CACHE_MMU_TABLE_ENTRIES]",
                     "SKR_LD_CACHE_MMU_MAILBOX_OFFSET = 0x1000",
                     "SKR_LD_CACHE_MMU_PROFILE14_MAILBOX UINT64_C(0xb0201000)",
                     "SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC",
                     "SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA"):
            self.assertIn(text, self.header)
        builder = self.header.split(
            "static inline int skr_linux_direct_cache_mmu_build", 1)[1]
        self.assertIn("offsetof(SkrLinuxDirectCacheMmuTables, l3_runtime)",
                      builder)
        self.assertIn("page * SKR_LD_CACHE_MMU_PAGE_BYTES ==", builder)
        self.assertIn("SKR_LD_CACHE_MMU_MAILBOX_OFFSET", builder)
        self.assertIn("SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC |", builder)
        self.assertIn("SKR_LD_CACHE_MMU_BLOCK_XN", builder)

    def test_v3_is_el3_a57_only_and_records_feature_evidence(self):
        self.assertIn("if (current_el != 12)", self.cache)
        self.assertIn("A57_MIDR_IMPLEMENTER_PART", self.cache)
        self.assertIn("id_aa64mmfr0_el1", self.cache)
        self.assertIn("S3_1_C15_C2_1", self.cache)
        self.assertIn("SKR_LD_CACHE_MMU_UNSUPPORTED_GRANULE", self.cache)
        for address in ("0xb0200000", "0xb0400000", "0xb4000000", "0xb5100000",
                        "0xe5000000"):
            self.assertIn(address, self.header)
        self.assertIn("skr_linux_direct_cache_mmu_profile14_layout", self.cache)
        self.assertIn("skr_linux_direct_cache_mmu_profile15_layout", self.header)
        self.assertIn("skr_linux_direct_cache_mmu_build_profile15", self.header)
        self.assertIn("#ifdef SKR_LINUX_DIRECT_NATIVE", self.cache)
        self.assertIn("SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA", self.cache)
        self.assertIn("skr_linux_direct_cache_mmu_profile15_layout", self.cache)
        self.assertIn("skr_linux_direct_cache_mmu_build_profile15", self.cache)
        evidence = self.cache.split(
            "void skr_linux_direct_cache_mmu_progress", 1
        )[1].split("skr_linux_direct_cache_mmu_prepare", 1)[0]
        for field in ("readback->tcr", "readback->mair",
                      "readback->sctlr",
                      "readback->ttbr0"):
            self.assertIn(field, evidence)

    def test_progress_failure_is_terminal_and_v2_range_is_unchanged(self):
        public = (ROOT / "include/skrillex/linux_direct.h").read_text()
        abi = (ROOT / "source/linux_direct_runtime_abi.c").read_text()
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_BEGIN = 17", public)
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_READY = 18", public)
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED = 19", public)
        self.assertIn("SKR_LINUX_DIRECT_PROGRESS_LAST", abi)
        branch = self.runtime.split(
            "SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED", 1
        )[1].split("return;", 1)[0]
        self.assertIn("SKR_LINUX_DIRECT_RUNTIME_CACHE_MMU_REJECTED", branch)
        self.assertIn("publish_rejected", branch)

    def test_build_variant_is_separate_from_standard_and_v2(self):
        script = (ROOT / "tools/exoboot/build_linux_direct_runtime.sh").read_text()
        self.assertIn("cache-mmu)", script)
        self.assertIn("image=linux-direct-elf4-cache-v3", script)
        self.assertIn("cache_mmu_define=-DSKR_LINUX_DIRECT_CACHE_MMU=1", script)
        self.assertIn("progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1", script)
        standard = script.split("case \"$variant\" in", 1)[1].split(
            "progress)", 1)[0]
        self.assertNotIn("SKR_LINUX_DIRECT_PROGRESS", standard)
        self.assertNotIn("SKR_LINUX_DIRECT_CACHE_MMU", standard)


if __name__ == "__main__":
    unittest.main()
