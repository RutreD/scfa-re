package dev.draiget.scfare;

import static org.junit.Assert.*;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Collections;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class GameFilesVerifyTest {
    @Rule public final TemporaryFolder folder = new TemporaryFolder();

    @Test public void isIntactFileAcceptsValidZipAndRejectsMismatchOrCorruption() throws IOException {
        File dir = folder.newFolder("intact");
        File validScd = new File(dir, "units.scd");
        writeZip(validScd, "a.lua", "return 1\n", ZipEntry.DEFLATED);
        assertTrue(GameFiles.isIntactFile(validScd, validScd.length()));
        assertFalse(GameFiles.isIntactFile(validScd, validScd.length() + 1));

        File corruptScd = new File(dir, "corrupt.scd");
        byte[] garbage = "not a zip archive at all".getBytes(StandardCharsets.UTF_8);
        Files.write(corruptScd.toPath(), garbage);
        assertFalse(GameFiles.isIntactFile(corruptScd, garbage.length));

        File plain = new File(dir, "sound.xwb");
        byte[] bytes = {1, 2, 3, 4, 5};
        Files.write(plain.toPath(), bytes);
        assertTrue(GameFiles.isIntactFile(plain, bytes.length));
        assertFalse(GameFiles.isIntactFile(plain, bytes.length - 1));
    }

    @Test public void verifyHomeAgainstOfferPassesAndRepairsStaleFaPath() throws IOException {
        File home = folder.newFolder("home-ok");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(unitsScd))) {
            writeEntry(out, "deflated.lua", "local x = 1\n", ZipEntry.DEFLATED);
            writeEntry(out, "stored.lua", "local y = 2\n", ZipEntry.STORED);
        }
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "-- lua\n", ZipEntry.DEFLATED);
        File unitsNx2 = new File(fafGamedata, "units.nx2");
        writeZip(unitsNx2, "unit.bp", "UnitBlueprint {}\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        File faPathFile = new File(home, "faf/fa_path.lua");
        Files.write(faPathFile.toPath(), "fa_path = \"/stale/fa\"\nGameType = \"faf\"\n"
            .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", luaNx2.length()),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", unitsNx2.length()),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertTrue(result.isOk());
        assertEquals(3, result.archivesChecked);
        assertTrue(result.bytesChecked > 0);
        assertTrue(result.repairedFaPath);
        String updated = new String(Files.readAllBytes(faPathFile.toPath()), StandardCharsets.UTF_8);
        assertEquals(new File(home, "fa").getPath(), GameFiles.parseFaPath(updated));
    }

    @Test public void verifyHomeAgainstOfferDetectsCrcBitFlipInStoredEntry() throws IOException {
        File home = folder.newFolder("home-crc");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        byte[] payload = "ABCDEFGHIJKLMNOPQRSTUVWX".getBytes(StandardCharsets.UTF_8);
        File brokenScd = new File(faGamedata, "units.scd");
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(brokenScd))) {
            ZipEntry entry = new ZipEntry("stored.bin");
            entry.setMethod(ZipEntry.STORED);
            entry.setSize(payload.length);
            entry.setCompressedSize(payload.length);
            CRC32 crc = new CRC32();
            crc.update(payload);
            entry.setCrc(crc.getValue());
            out.putNextEntry(entry);
            out.write(payload);
            out.closeEntry();
        }
        // Flip one byte inside the stored payload while leaving ZIP headers and file length intact.
        byte[] archiveBytes = Files.readAllBytes(brokenScd.toPath());
        int idx = indexOf(archiveBytes, payload);
        assertTrue("payload not found in stored zip", idx >= 0);
        archiveBytes[idx + 5] ^= 0xFF;
        Files.write(brokenScd.toPath(), archiveBytes);
        assertTrue("header still parses", GameFiles.isValidZipHeader(brokenScd));

        File intactNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(intactNx2, "init.lua", "-- ok\n", ZipEntry.DEFLATED);
        File unitsNx2 = new File(fafGamedata, "units.nx2");
        writeZip(unitsNx2, "u.bp", "UnitBlueprint {}\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", brokenScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", intactNx2.length()),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", unitsNx2.length()),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertEquals(Collections.singletonList("fa/gamedata/units.scd"), result.brokenPaths);
        assertTrue(result.missingItems.isEmpty());
        assertTrue(brokenScd.exists());
        assertTrue(intactNx2.exists());
    }

    @Test public void verifyHomeAgainstOfferDetectsTruncatedArchiveAndMissingRequiredFiles() throws IOException {
        File home = folder.newFolder("home-missing");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return {}\n", ZipEntry.DEFLATED);
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "some content to truncate\n", ZipEntry.DEFLATED);
        byte[] all = Files.readAllBytes(luaNx2.toPath());
        byte[] truncated = new byte[all.length / 2];
        System.arraycopy(all, 0, truncated, 0, truncated.length);
        Files.write(luaNx2.toPath(), truncated);

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", all.length),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", 500L),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", 10L)));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertTrue(result.brokenPaths.contains("faf/gamedata/lua.nx2"));
        assertTrue(result.missingItems.contains("faf/gamedata/units.nx2"));
        assertTrue(result.missingItems.contains("faf/bin/init_faf.lua"));
        assertTrue(result.missingItems.contains("faf/fa_path.lua"));
    }

    @Test public void verifyHomeAgainstOfferDetectsCorruptedFaPathFile() throws IOException {
        File home = folder.newFolder("home-bad-fapath");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return {}\n", ZipEntry.DEFLATED);
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "-- ok\n", ZipEntry.DEFLATED);
        File unitsNx2 = new File(fafGamedata, "units.nx2");
        writeZip(unitsNx2, "u.bp", "UnitBlueprint {}\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        File faPathFile = new File(home, "faf/fa_path.lua");
        Files.write(faPathFile.toPath(), "corrupted garbage\n".getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", luaNx2.length()),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", unitsNx2.length()),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertEquals(Collections.singletonList("faf/fa_path.lua"), result.brokenPaths);
        assertTrue(result.missingItems.isEmpty());
        assertTrue(faPathFile.exists());
    }

    @Test public void verifyHomeAgainstOfferHandlesZeroByteArchiveSafely() throws IOException {
        File home = folder.newFolder("home-edge");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        File emptyScd = new File(faGamedata, "empty.scd");
        assertTrue(emptyScd.createNewFile());
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "-- ok\n", ZipEntry.DEFLATED);
        File unitsNx2 = new File(fafGamedata, "units.nx2");
        writeZip(unitsNx2, "u.bp", "UnitBlueprint {}\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/empty.scd", 0L),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", luaNx2.length()),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", unitsNx2.length()),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertEquals(Collections.singletonList("fa/gamedata/empty.scd"), result.brokenPaths);
        assertTrue(result.missingItems.isEmpty());
    }

    @Test public void installRepairedFilesReplacesOnlyTargetAndPreservesSiblings() throws IOException {
        File fa = folder.newFolder("fa");
        File faGamedata = new File(fa, "gamedata");
        File part = folder.newFolder("fa.part");
        File partGamedata = new File(part, "gamedata");
        assertTrue(faGamedata.mkdirs());
        assertTrue(partGamedata.mkdirs());

        File keep = new File(faGamedata, "keep.scd");
        File target = new File(faGamedata, "fix.scd");
        File replacement = new File(partGamedata, "fix.scd");
        Files.write(keep.toPath(), "intact".getBytes(StandardCharsets.UTF_8));
        Files.write(target.toPath(), "broken".getBytes(StandardCharsets.UTF_8));
        Files.write(replacement.toPath(), "repaired".getBytes(StandardCharsets.UTF_8));

        GameFiles.installRepairedFiles(part, fa, Collections.singletonList("gamedata/fix.scd"),
            new AtomicBoolean(false));

        assertEquals("intact", new String(Files.readAllBytes(keep.toPath()), StandardCharsets.UTF_8));
        assertEquals("repaired", new String(Files.readAllBytes(target.toPath()), StandardCharsets.UTF_8));
        assertFalse(replacement.exists());
    }

    @Test public void verifyHomeAgainstOfferPassesWhenAllFaAndFafMatch() throws IOException {
        File home = folder.newFolder("offer-ok");
        File faGamedata = new File(home, "fa/gamedata");
        File faSounds = new File(home, "fa/sounds");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(faSounds.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return 1\n", ZipEntry.DEFLATED);
        File uiSound = new File(faSounds, "ui.xwb");
        byte[] soundBytes = {1, 2, 3, 4, 5, 6, 7};
        Files.write(uiSound.toPath(), soundBytes);
        File initFaf = new File(fafBin, "init_faf.lua");
        byte[] initBytes = "-- init\n".getBytes(StandardCharsets.UTF_8);
        Files.write(initFaf.toPath(), initBytes);
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "-- lua\n", ZipEntry.DEFLATED);
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "fa/sounds/ui.xwb", uiSound.length()),
                new PcShare.Shared("3", "faf/bin/init_faf.lua", initFaf.length()),
                new PcShare.Shared("4", "faf/gamedata/lua.nx2", luaNx2.length()),
                new PcShare.Shared("5", "mods/list.json", 2)));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertTrue(result.isOk());
        assertFalse(result.hasFaIssues());
        assertFalse(result.hasFafIssues());
        assertEquals(4, result.filesChecked);
        assertEquals(2, result.archivesChecked);
        assertEquals(0L, result.repairBytes);
    }

    @Test public void verifyHomeAgainstOfferDetectsMissingNonArchiveAndSizeMismatchAndCrcBitFlip() throws IOException {
        File home = folder.newFolder("offer-issues");
        File faGamedata = new File(home, "fa/gamedata");
        File faMovies = new File(home, "fa/movies");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(faMovies.mkdirs());
        assertTrue(fafBin.mkdirs());

        byte[] payload = "ABCDEFGHIJKLMNOPQRSTUVWX".getBytes(StandardCharsets.UTF_8);
        File brokenScd = new File(faGamedata, "units.scd");
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(brokenScd))) {
            ZipEntry entry = new ZipEntry("stored.bin");
            entry.setMethod(ZipEntry.STORED);
            entry.setSize(payload.length);
            entry.setCompressedSize(payload.length);
            CRC32 crc = new CRC32();
            crc.update(payload);
            entry.setCrc(crc.getValue());
            out.putNextEntry(entry);
            out.write(payload);
            out.closeEntry();
        }
        byte[] archiveBytes = Files.readAllBytes(brokenScd.toPath());
        int idx = indexOf(archiveBytes, payload);
        assertTrue("payload not found in stored zip", idx >= 0);
        archiveBytes[idx + 3] ^= 0xFF;
        Files.write(brokenScd.toPath(), archiveBytes);

        File shortMovie = new File(faMovies, "intro.sfd");
        Files.write(shortMovie.toPath(), new byte[100]);
        File initFaf = new File(fafBin, "init_faf.lua");
        byte[] initBytes = "-- init\n".getBytes(StandardCharsets.UTF_8);
        Files.write(initFaf.toPath(), initBytes);
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        long missingSoundSize = 1234L;
        long missingUnitsSize = 4567L;
        long movieExpectedSize = 500L;
        long brokenScdSize = brokenScd.length();
        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/sounds/missing.xwb", missingSoundSize),
                new PcShare.Shared("2", "faf/gamedata/units.nx2", missingUnitsSize),
                new PcShare.Shared("3", "fa/movies/intro.sfd", movieExpectedSize),
                new PcShare.Shared("4", "fa/gamedata/units.scd", brokenScdSize),
                new PcShare.Shared("5", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertTrue(result.hasFaIssues());
        assertTrue(result.hasFafIssues());
        assertEquals(3, result.faIssueCount());
        assertEquals(1, result.fafIssueCount());
        assertEquals(5, result.filesChecked);
        assertTrue(result.missingItems.contains("fa/sounds/missing.xwb"));
        assertTrue(result.missingItems.contains("faf/gamedata/units.nx2"));
        assertTrue(result.brokenPaths.contains("fa/movies/intro.sfd"));
        assertTrue(result.brokenPaths.contains("fa/gamedata/units.scd"));
        assertEquals(missingSoundSize + missingUnitsSize + movieExpectedSize + brokenScdSize, result.repairBytes);

        PcShare.Offer faOnlyOffer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess2",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/sounds/missing.xwb", missingSoundSize),
                new PcShare.Shared("2", "faf/bin/init_faf.lua", initFaf.length())));
        GameFiles.VerifyResult faOnly = GameFiles.verifyHomeAgainstOffer(home, faOnlyOffer, null,
            new AtomicBoolean(false));
        assertTrue(faOnly.hasFaIssues());
        assertFalse(faOnly.hasFafIssues());
    }

    @Test public void verifyHomeAgainstOfferFlagsMissingFaScdWhenOfferLacksFaGamedata() throws IOException {
        File home = folder.newFolder("offer-no-scd");
        File faGamedata = new File(home, "fa/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer incompleteOffer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess3",
            Collections.singletonList(new PcShare.Shared("1", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, incompleteOffer, null,
            new AtomicBoolean(false));
        assertFalse(result.isOk());
        assertTrue(result.missingItems.contains("fa/gamedata/*.scd"));
        assertTrue(result.faIssueCount() > 0);
        assertEquals(0, result.fafIssueCount());
    }

    @Test public void buildReceivePlanForcesBrokenFilesWithoutDeletingOriginals() throws IOException {
        File fa = folder.newFolder("fa-force");
        File faGamedata = new File(fa, "gamedata");
        assertTrue(faGamedata.mkdirs());

        byte[] payload = "ABCDEFGHIJKLMNOPQRSTUVWX".getBytes(StandardCharsets.UTF_8);
        File brokenScd = new File(faGamedata, "units.scd");
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(brokenScd))) {
            ZipEntry entry = new ZipEntry("stored.bin");
            entry.setMethod(ZipEntry.STORED);
            entry.setSize(payload.length);
            entry.setCompressedSize(payload.length);
            CRC32 crc = new CRC32();
            crc.update(payload);
            entry.setCrc(crc.getValue());
            out.putNextEntry(entry);
            out.write(payload);
            out.closeEntry();
        }
        byte[] archiveBytes = Files.readAllBytes(brokenScd.toPath());
        int idx = indexOf(archiveBytes, payload);
        assertTrue(idx >= 0);
        archiveBytes[idx + 2] ^= 0xFF;
        Files.write(brokenScd.toPath(), archiveBytes);

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess-force",
            Collections.singletonList(new PcShare.Shared("1", "fa/gamedata/units.scd", brokenScd.length())));

        GameFiles.ReceivePlan skipped = GameFiles.buildReceivePlan(fa, offer, null);
        assertNotNull(skipped);
        assertTrue(skipped.incremental);
        assertTrue(skipped.neededFiles.isEmpty());

        GameFiles.ReceivePlan forced = GameFiles.buildReceivePlan(fa, offer,
            Collections.singleton("fa/gamedata/units.scd"));
        assertNotNull(forced);
        assertTrue(forced.incremental);
        assertEquals(1, forced.fileCount());
        assertEquals("fa/gamedata/units.scd", forced.neededFiles.get(0).name);
        assertTrue(brokenScd.isFile());
    }

    @Test public void aResumedTransferPlansOnlyWhatIsStillToCome() throws IOException {
        File part = folder.newFolder("fa.part");
        assertTrue(new File(part, "gamedata").mkdirs());
        Files.write(new File(part, ".source").toPath(), "computer PC".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(part, "gamedata/units.scd").toPath(), new byte[30]);
        Files.write(new File(part, "gamedata/lua.scd").toPath(), new byte[50]);
        Files.write(new File(part, "gamedata/loc.scd").toPath(), new byte[9]);
        java.util.List<PcShare.Shared> files = java.util.Arrays.asList(
            new PcShare.Shared("1", "fa/gamedata/units.scd", 100),
            new PcShare.Shared("2", "fa/gamedata/lua.scd", 50),
            new PcShare.Shared("3", "fa/gamedata/loc.scd", 8), // longer than the computer's: it starts over
            new PcShare.Shared("4", "fa/gamedata/env.scd", 7));
        assertEquals(70 + 0 + 8 + 7, GameFiles.toFetch(part, "PC", files));
        assertEquals("another computer's files start over", 165, GameFiles.toFetch(part, "Laptop", files));

        File lua = new File(folder.newFolder("faf.part"), "lua.nx2");
        assertEquals(40, FafFiles.toFetch(lua, 40));
        Files.write(new File(lua.getPath() + ".part").toPath(), new byte[15]);
        assertEquals(25, FafFiles.toFetch(lua, 40));
        assertEquals("not this file's start", 14, FafFiles.toFetch(lua, 14));
        Files.write(lua.toPath(), new byte[40]);
        assertEquals(0, FafFiles.toFetch(lua, 40));
        assertEquals("of no known size", 0, FafFiles.toFetch(lua, -1));
    }

    @Test public void verifyHomeAgainstOfferAcceptsDifferentSizeInitFafLuaAndFlagsEmptyOrMissing()
        throws IOException {
        File home = folder.newFolder("offer-init-size");
        File faGamedata = new File(home, "fa/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());
        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return 1\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- android downloaded init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess-init",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/bin/init_faf.lua", initFaf.length() + 999L)));

        GameFiles.VerifyResult diffSize = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertTrue(diffSize.isOk());

        Files.write(initFaf.toPath(), new byte[0]);
        GameFiles.VerifyResult emptyInit = GameFiles.verifyHomeAgainstOffer(home, offer, null,
            new AtomicBoolean(false));
        assertFalse(emptyInit.isOk());
        assertEquals(Collections.singletonList("faf/bin/init_faf.lua"), emptyInit.brokenPaths);

        assertTrue(initFaf.delete());
        GameFiles.VerifyResult missingInit = GameFiles.verifyHomeAgainstOffer(home, offer, null,
            new AtomicBoolean(false));
        assertFalse(missingInit.isOk());
        assertEquals(Collections.singletonList("faf/bin/init_faf.lua"), missingInit.missingItems);
    }

    @Test public void verifyHomeAgainstOfferWorksWithUnmigratedLegacyFaforeverFolder() throws IOException {
        File home = folder.newFolder("legacy-verify");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, ".faforever/gamedata");
        File fafBin = new File(home, ".faforever/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return 1\n", ZipEntry.DEFLATED);
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "-- ok\n", ZipEntry.DEFLATED);
        File unitsNx2 = new File(fafGamedata, "units.nx2");
        writeZip(unitsNx2, "u.bp", "UnitBlueprint {}\n", ZipEntry.DEFLATED);
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, ".faforever/fa_path.lua").toPath(),
            ("fa_path = \"" + new File(home, "fa").getPath().replace("\\", "\\\\") + "\"\n")
                .getBytes(StandardCharsets.UTF_8));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess-legacy",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", luaNx2.length()),
                new PcShare.Shared("3", "faf/gamedata/units.nx2", unitsNx2.length()),
                new PcShare.Shared("4", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.VerifyResult result = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertTrue(result.isOk());
        assertEquals(0, result.faIssueCount());
        assertEquals(0, result.fafIssueCount());
    }

    @Test public void verifyHomeAgainstOfferTakesFafPackagesOfAnotherVersionForWhole() throws IOException {
        File home = folder.newFolder("offer-other-faf");
        File faGamedata = new File(home, "fa/gamedata");
        File fafGamedata = new File(home, "faf/gamedata");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(fafGamedata.mkdirs());
        assertTrue(fafBin.mkdirs());
        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return 1\n", ZipEntry.DEFLATED);
        File luaNx2 = new File(fafGamedata, "lua.nx2");
        writeZip(luaNx2, "init.lua", "ABCDEFGHIJKLMNOPQRSTUVWX", ZipEntry.STORED);
        Files.write(new File(fafBin, "init_faf.lua").toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        writeFaPath(new File(home, "faf"), home, "3840");

        PcShare.Offer older = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess-older",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "faf/gamedata/lua.nx2", luaNx2.length() + 77L),
                new PcShare.Shared("3", "faf/bin/init_faf.lua", 9L)));
        GameFiles.VerifyResult healthy = GameFiles.verifyHomeAgainstOffer(home, older, null, new AtomicBoolean(false));
        assertTrue(healthy.brokenPaths.toString(), healthy.isOk());
        assertEquals(2, healthy.archivesChecked);

        byte[] archive = Files.readAllBytes(luaNx2.toPath());
        archive[indexOf(archive, "ABCDEFGH".getBytes(StandardCharsets.UTF_8))] ^= 0xFF;
        Files.write(luaNx2.toPath(), archive);
        GameFiles.VerifyResult damaged = GameFiles.verifyHomeAgainstOffer(home, older, null, new AtomicBoolean(false));
        assertEquals(Collections.singletonList("faf/gamedata/lua.nx2"), damaged.brokenPaths);
    }

    @Test public void takeOutUnreadableNamesTheDamagedArchivesAndKeepsTheRest() throws IOException {
        File part = folder.newFolder("fa-damaged.part");
        assertTrue(new File(part, "gamedata").mkdirs());
        assertTrue(new File(part, "maps").mkdirs());
        writeZip(new File(part, "gamedata/units.scd"), "u.lua", "return 1\n", ZipEntry.DEFLATED);
        Files.write(new File(part, "gamedata/broken.scd").toPath(), "no archive".getBytes(StandardCharsets.UTF_8));
        assertTrue(new File(part, "maps/empty.zip").createNewFile());
        Files.write(new File(part, "maps/readme.txt").toPath(), new byte[0]);
        // These two open, but a file in them is damaged.
        for (String name : new String[] {"inside.scd", "again.scd"}) {
            File damaged = new File(part, "gamedata/" + name);
            writeZip(damaged, "u.lua", "ABCDEFGH", ZipEntry.STORED);
            byte[] archive = Files.readAllBytes(damaged.toPath());
            archive[indexOf(archive, "ABCDEFGH".getBytes(StandardCharsets.UTF_8))] ^= 0xFF;
            Files.write(damaged.toPath(), archive);
        }

        java.util.List<String> good = new java.util.ArrayList<>();
        java.util.Set<String> broken = java.util.Set.of("fa/gamedata/units.scd", "fa/gamedata/again.scd");
        java.util.List<String> leftOut = GameFiles.takeOutUnreadable(part, java.util.Arrays.asList(
            new PcShare.Shared("1", "fa/gamedata/units.scd", 1L),
            new PcShare.Shared("2", "fa/gamedata/broken.scd", 10L),
            new PcShare.Shared("3", "fa/maps/empty.zip", 0L),
            new PcShare.Shared("4", "fa/maps/readme.txt", 0L),
            new PcShare.Shared("5", "fa/gamedata/inside.scd", 1L),
            new PcShare.Shared("6", "fa/gamedata/again.scd", 1L)), broken, good, new AtomicBoolean());
        assertEquals("again.scd was to replace a damaged one, so it is read whole",
            java.util.Arrays.asList("fa/gamedata/broken.scd", "fa/maps/empty.zip", "fa/gamedata/again.scd"), leftOut);
        assertEquals(java.util.Arrays.asList("gamedata/units.scd", "maps/readme.txt", "gamedata/inside.scd"), good);
        assertTrue(new File(part, "gamedata/units.scd").isFile());
        assertFalse("mustn't go into place with the others", new File(part, "gamedata/broken.scd").exists());
    }

    @Test public void lastVerifyKeepsWhatAnImportDidntPutRight() {
        java.util.Set<String> broken = java.util.Set.of("fa/gamedata/a.scd", "fa/gamedata/b.scd", "faf/gamedata/lua.nx2");
        GameFiles.LastVerify found = new GameFiles.LastVerify(5L, 3, 1, broken);

        GameFiles.LastVerify faIn = found.after(GameFiles.Kind.FA, Collections.emptyList());
        assertEquals("FAF's repair hasn't run yet", java.util.Set.of("faf/gamedata/lua.nx2"), faIn.broken);
        assertEquals(GameFiles.LastVerify.UNKNOWN, faIn.issues(GameFiles.Kind.FA));
        assertEquals(1, faIn.issues(GameFiles.Kind.FAF));
        assertNull("nothing is left of it", faIn.after(GameFiles.Kind.FAF, Collections.emptyList()));

        GameFiles.LastVerify oneLeftOut = found.after(GameFiles.Kind.FA,
            java.util.Arrays.asList("fa/gamedata/b.scd", "fa/maps/new.zip"));
        assertEquals("a missing file that couldn't come is still missing", 2, oneLeftOut.issues(GameFiles.Kind.FA));
        assertEquals(java.util.Set.of("fa/gamedata/b.scd", "fa/maps/new.zip", "faf/gamedata/lua.nx2"),
            oneLeftOut.broken);

        GameFiles.LastVerify first = new GameFiles.LastVerify(5L, GameFiles.LastVerify.UNKNOWN,
            GameFiles.LastVerify.UNKNOWN, Collections.emptySet());
        assertNull("a whole first install leaves nothing to say",
            first.after(GameFiles.Kind.FA, Collections.emptyList()));
        assertEquals("one that left a file out says so", 1, first.after(GameFiles.Kind.FA,
            Collections.singletonList("fa/gamedata/a.scd")).issues(GameFiles.Kind.FA));

        GameFiles.LastVerify fafWhole = new GameFiles.LastVerify(5L, 1, 0, java.util.Set.of("fa/gamedata/a.scd"))
            .after(GameFiles.Kind.FA, Collections.emptyList());
        assertEquals("FAF's files are still verified", 0, fafWhole.issues(GameFiles.Kind.FAF));

        GameFiles.LastVerify steamVerified = found.verified(GameFiles.Kind.FA, 99L);
        assertEquals(99L, steamVerified.timeMs(GameFiles.Kind.FA));
        assertEquals("FAF keeps its own verification timestamp", 5L, steamVerified.timeMs(GameFiles.Kind.FAF));
        assertEquals(0, steamVerified.issues(GameFiles.Kind.FA));
        assertEquals(1, steamVerified.issues(GameFiles.Kind.FAF));
        assertEquals(java.util.Set.of("faf/gamedata/lua.nx2"), steamVerified.broken);
    }

    @Test public void cancelledSteamVerifyLeavesUnfinishedMarkerUntilDone() throws IOException {
        File home = folder.newFolder("steam-cancel");
        File fa = new File(home, "fa");
        File faGamedata = new File(fa, "gamedata");
        File faSounds = new File(fa, "sounds");
        File fafBin = new File(home, "faf/bin");
        assertTrue(faGamedata.mkdirs());
        assertTrue(faSounds.mkdirs());
        assertTrue(fafBin.mkdirs());

        File unitsScd = new File(faGamedata, "units.scd");
        writeZip(unitsScd, "u.lua", "return 1\n", ZipEntry.DEFLATED);
        File soundFile = new File(faSounds, "ui.xwb");
        Files.write(soundFile.toPath(), new byte[16]); // pre-allocated zeros, right length
        File initFaf = new File(fafBin, "init_faf.lua");
        Files.write(initFaf.toPath(), "-- init\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(home, "faf/fa_path.lua").toPath(),
            ("fa_path = \"" + fa.getPath().replace("\\", "\\\\") + "\"\n").getBytes(StandardCharsets.UTF_8));

        assertTrue(GameFiles.faReady(fa));

        // Cancelling while Steam is still checking (looking = true) must not mark the game as damaged.
        int cancelledWhileChecking = GameFiles.runFaVerify(fa, watch -> {
            assertTrue(watch.fetched(8, 16, true));
            return SteamDownload.Problem.STOPPED.ordinal();
        }, (done, total, looking) -> true, null);
        assertEquals(SteamDownload.Problem.STOPPED.ordinal(), cancelledWhileChecking);
        assertFalse(GameFiles.hasUnfinishedFaRepair(fa));
        assertTrue(GameFiles.faReady(fa));

        // If writing the marker fails before files change, the callback returns false so native code aborts early.
        File notADir = folder.newFile("not-a-dir");
        IOException[] markerError = {null};
        int blocked = GameFiles.runFaVerify(notADir, watch -> {
            assertFalse("must abort before modifying files when marker cannot be written", watch.fetched(0, 16, false));
            return SteamDownload.Problem.STOPPED.ordinal();
        }, (done, total, looking) -> true, markerError);
        assertEquals(SteamDownload.Problem.STOPPED.ordinal(), blocked);
        assertNotNull("marker write failure must be reported", markerError[0]);

        // Cancelling once Steam transitions to writing (looking = false) leaves the marker until DONE.
        int cancelledWhileWriting = GameFiles.runFaVerify(fa, watch -> {
            assertTrue(watch.fetched(8, 16, true));
            assertTrue(watch.fetched(8, 16, false));
            return SteamDownload.Problem.STOPPED.ordinal();
        }, (done, total, looking) -> true, null);
        assertEquals(SteamDownload.Problem.STOPPED.ordinal(), cancelledWhileWriting);
        assertTrue(GameFiles.hasUnfinishedFaRepair(fa));
        assertFalse("unfinished repair must block ready()", GameFiles.faReady(fa));

        PcShare.Offer offer = new PcShare.Offer("PC", "127.0.0.1", PcShare.PORT, "sess-steam-cancel",
            java.util.Arrays.asList(
                new PcShare.Shared("1", "fa/gamedata/units.scd", unitsScd.length()),
                new PcShare.Shared("2", "fa/sounds/ui.xwb", soundFile.length()),
                new PcShare.Shared("3", "faf/bin/init_faf.lua", initFaf.length())));

        GameFiles.ReceivePlan pcPlan = GameFiles.buildReceivePlan(fa, offer, null);
        assertNotNull(pcPlan);
        assertFalse("PC transfer must not trust zero-filled files incrementally", pcPlan.incremental);

        GameFiles.VerifyResult pcVerify = GameFiles.verifyHomeAgainstOffer(home, offer, null, new AtomicBoolean(false));
        assertFalse("PC verify must not pass while Steam repair is unfinished", pcVerify.isOk());
        assertTrue(pcVerify.brokenPaths.contains("fa/sounds/ui.xwb"));

        // A partial import missing some FA_FOLDERS must keep the marker; a full import clears it.
        File partialImport = folder.newFolder("partial-fa");
        assertTrue(new File(partialImport, "gamedata").mkdirs());
        writeZip(new File(partialImport, "gamedata/units.scd"), "u.lua", "return 1\n", ZipEntry.DEFLATED);
        assertEquals(GameFiles.Result.Status.OK,
            GameFiles.put(partialImport, fa, new AtomicBoolean(false)).status);
        assertTrue("partial import without movies/maps must not clear marker", GameFiles.hasUnfinishedFaRepair(fa));

        File fullImport = folder.newFolder("full-fa");
        for (String name : new String[] {"gamedata", "fonts", "sounds", "movies", "maps"}) {
            assertTrue(new File(fullImport, name).mkdirs());
        }
        writeZip(new File(fullImport, "gamedata/units.scd"), "u.lua", "return 1\n", ZipEntry.DEFLATED);
        assertEquals(GameFiles.Result.Status.OK,
            GameFiles.put(fullImport, fa, new AtomicBoolean(false)).status);
        assertFalse("full import of all FA folders clears marker", GameFiles.hasUnfinishedFaRepair(fa));
        assertTrue(GameFiles.faReady(fa));

        // Completing Steam verify with DONE also clears the marker.
        assertEquals(SteamDownload.Problem.STOPPED.ordinal(), GameFiles.runFaVerify(fa, watch -> {
            assertTrue(watch.fetched(0, 16, false));
            return SteamDownload.Problem.STOPPED.ordinal();
        }, (done, total, looking) -> true, null));
        assertTrue(GameFiles.hasUnfinishedFaRepair(fa));

        int completed = GameFiles.runFaVerify(fa, watch -> {
            assertTrue(watch.fetched(16, 16, false));
            return SteamDownload.DONE;
        }, (done, total, looking) -> true, null);
        assertEquals(SteamDownload.DONE, completed);
        assertFalse(GameFiles.hasUnfinishedFaRepair(fa));
        assertTrue(GameFiles.faReady(fa));
    }

    @Test public void forgetPartsRemovesOnlyTheBrokenFilesDownloads() throws IOException {
        File home = folder.newFolder("home-parts");
        assertTrue(new File(home, "faf").mkdirs());
        assertTrue(new File(home, "fa.part/gamedata").mkdirs());
        assertTrue(new File(home, "faf.part/gamedata").mkdirs());
        File faBroken = new File(home, "fa.part/gamedata/a.scd");
        File faOther = new File(home, "fa.part/gamedata/b.scd");
        File fafBroken = new File(home, "faf.part/gamedata/lua.nx2.part");
        File fafOther = new File(home, "faf.part/gamedata/units.nx2");
        for (File file : new File[] {faBroken, faOther, fafBroken, fafOther}) {
            assertTrue(file.createNewFile());
        }
        GameFiles.forgetParts(home, java.util.Set.of("fa/gamedata/a.scd", "faf/gamedata/lua.nx2"));
        assertFalse(faBroken.exists());
        assertFalse(fafBroken.exists());
        assertTrue(faOther.exists());
        assertTrue(fafOther.exists());
    }

    private static void writeFaPath(File faf, File home, String version) throws IOException {
        GameFiles.writeFaPath(new File(faf, "fa_path.lua"), new File(home, "fa"), Integer.parseInt(version), "test");
    }

    private static void writeZip(File file, String entryName, String content, int method) throws IOException {
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(file))) {
            writeEntry(out, entryName, content, method);
        }
    }

    private static void writeEntry(ZipOutputStream out, String entryName, String content, int method)
        throws IOException {
        byte[] bytes = content.getBytes(StandardCharsets.UTF_8);
        ZipEntry entry = new ZipEntry(entryName);
        entry.setMethod(method);
        if (method == ZipEntry.STORED) {
            entry.setSize(bytes.length);
            entry.setCompressedSize(bytes.length);
            CRC32 crc = new CRC32();
            crc.update(bytes);
            entry.setCrc(crc.getValue());
        }
        out.putNextEntry(entry);
        out.write(bytes);
        out.closeEntry();
    }

    private static int indexOf(byte[] haystack, byte[] needle) {
        outer:
        for (int i = 0; i <= haystack.length - needle.length; i++) {
            for (int j = 0; j < needle.length; j++) {
                if (haystack[i + j] != needle[j]) {
                    continue outer;
                }
            }
            return i;
        }
        return -1;
    }
}
