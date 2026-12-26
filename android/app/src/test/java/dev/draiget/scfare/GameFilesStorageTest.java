package dev.draiget.scfare;

import static org.junit.Assert.*;

import java.io.File;
import java.io.IOException;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class GameFilesStorageTest {
    @Rule public final TemporaryFolder folder = new TemporaryFolder();

    @Test public void resolvesPrimarySubfolders() {
        File primary = new File("/storage/emulated/0");
        File storage = new File("/storage");
        assertEquals(new File(primary, "Games/SCFA"),
            GameFiles.resolveDocumentId("primary:Games/SCFA", primary, storage));
        assertEquals(new File(primary, "Games/SCFA"),
            GameFiles.resolveDocumentId("primary:Games/SCFA/", primary, storage));
        assertEquals(new File(primary, "SCFA"),
            GameFiles.resolveDocumentId("PRIMARY:SCFA", primary, storage));
    }

    @Test public void rejectsRootAndTraversalAndMalformedIds() {
        File primary = new File("/storage/emulated/0");
        File storage = new File("/storage");
        assertNull(GameFiles.resolveDocumentId(null, primary, storage));
        assertNull(GameFiles.resolveDocumentId("", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary", primary, storage));
        assertNull(GameFiles.resolveDocumentId(":Games/SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:/", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:/Games/SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:Games/../Other", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:Games/./SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:Games\\SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("primary:Games//SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("..:Games/SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("a/b:Games/SCFA", primary, storage));
    }

    @Test public void resolvesExistingSecondaryVolumeOnly() throws IOException {
        File primary = folder.newFolder("primary");
        File storage = folder.newFolder("storage");
        File sdCard = new File(storage, "1234-ABCD");
        assertTrue(sdCard.mkdir());

        assertEquals(new File(sdCard, "Games/SCFA"),
            GameFiles.resolveDocumentId("1234-ABCD:Games/SCFA", primary, storage));
        assertNull(GameFiles.resolveDocumentId("MISSING-VOL:Games/SCFA", primary, storage));
    }

    @Test public void parsesAndUpdatesStaleFaPath() {
        String content = "fa_path = \"/old/path/with \\\"quote\\\"/fa\"\r\n"
            + "GameType = \"faf\"\r\n"
            + "GameVersion = \"3840\"\r\n"
            + "ClientVersion = \"scfa-re-android dev\"\r\n";

        assertEquals("/old/path/with \"quote\"/fa", GameFiles.parseFaPath(content));
        assertNull(GameFiles.updatedFaPathContent(content, new File("/new/fa"), true));

        File newFa = new File("/storage/emulated/0/Games/SCFA/fa");
        String expectedFa = newFa.getPath().replace("\\", "\\\\").replace("\"", "\\\"");
        String updated = GameFiles.updatedFaPathContent(content, newFa, false);
        assertEquals("fa_path = \"" + expectedFa + "\"\r\n"
            + "GameType = \"faf\"\r\n"
            + "GameVersion = \"3840\"\r\n"
            + "ClientVersion = \"scfa-re-android dev\"\r\n", updated);
        assertNull(GameFiles.updatedFaPathContent(updated, newFa, newFa.getPath().equals(GameFiles.parseFaPath(updated))));
        assertNotNull(GameFiles.updatedFaPathContent(updated, new File("/other/fa"),
            new File("/other/fa").getPath().equals(GameFiles.parseFaPath(updated))));
        assertNull(GameFiles.parseFaPath("GameType = \"faf\"\n"));
        assertNull(GameFiles.updatedFaPathContent("GameType = \"faf\"\n", new File("/new/fa"), false));
    }
}
