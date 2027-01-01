package dev.draiget.scfare;

import static org.junit.Assert.*;

import java.io.File;
import java.io.IOException;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class PcShareTest {
    @Rule public final TemporaryFolder folder = new TemporaryFolder();

    @Test public void anEmptyFileArrivesToo() throws IOException {
        // Nobody is asked for it: there is nothing to take but its name.
        File out = new File(folder.getRoot(), "hook.lua");
        long[] heard = {-1};
        PcShare.fetchOnce("http://192.0.2.7/none", 0, out, bytes -> heard[0] = bytes, () -> false);
        assertTrue(out.isFile());
        assertEquals(0, heard[0]);
        PcShare.fetchOnce("http://192.0.2.7/none", 0, out, bytes -> {}, () -> false);
        assertTrue("again, after a transfer that broke off", out.isFile());
    }

    @Test public void othersLeavesOutTheComputerThatDidntAnswerAndOnesElsewhere() {
        PcShare.Pc asked = new PcShare.Pc("PC", "192.0.2.42", PcShare.PORT);
        PcShare.Pc otherPort = new PcShare.Pc("PC", "192.0.2.42", 40000);
        PcShare.Pc other = new PcShare.Pc("Laptop", "192.0.2.5", PcShare.PORT);
        PcShare.Pc elsewhere = new PcShare.Pc("Server", "203.0.113.8", PcShare.PORT);
        java.util.function.Predicate<String> local = host -> host.startsWith("192.0.2.");
        assertEquals(java.util.Arrays.asList(otherPort, other), PcShare.others(
            java.util.Arrays.asList(asked, otherPort, other, elsewhere), "192.0.2.42", PcShare.PORT, local));
        assertTrue(PcShare.others(java.util.Collections.singletonList(asked), "192.0.2.42", PcShare.PORT, local)
            .isEmpty());
    }

    @Test public void aComputersNameStaysOneShortLine() {
        assertEquals("Peter's PC", PcShare.shownName("Peter's PC", "192.0.2.5"));
        assertEquals("192.0.2.5", PcShare.shownName(" \n\u202E", "192.0.2.5"));
        assertEquals("My PC answers.", PcShare.shownName("My PC\n\n\n\tanswers.", "192.0.2.5"));
        assertEquals(41, PcShare.shownName("x".repeat(500), "192.0.2.5").length());
    }

    @Test public void parseQrAcceptsShareUrlsAndRejectsOthers() {
        PcShare.QrTarget http = PcShare.parseQr("http://192.0.2.42:53318/?pin=123456");
        assertNotNull(http);
        assertEquals("192.0.2.42", http.host);
        assertEquals(53318, http.port);
        assertEquals("123456", http.pin);
        assertFalse(http.apkOnly);

        PcShare.QrTarget defaultPort = PcShare.parseQr("  http://192.0.2.42/?pin=000123  ");
        assertNotNull(defaultPort);
        assertEquals("192.0.2.42", defaultPort.host);
        assertEquals(PcShare.PORT, defaultPort.port);
        assertEquals("000123", defaultPort.pin);
        assertFalse(defaultPort.apkOnly);

        PcShare.QrTarget deepLink =
            PcShare.parseQr("scfare://share?host=192.0.2.42&port=53318&pin=654321&name=TestPC");
        assertNotNull(deepLink);
        assertEquals("192.0.2.42", deepLink.host);
        assertEquals(53318, deepLink.port);
        assertEquals("654321", deepLink.pin);
        assertFalse(deepLink.apkOnly);

        PcShare.QrTarget apk = PcShare.parseQr("http://192.0.2.42:53318/apk?pin=123456");
        assertNotNull(apk);
        assertEquals("192.0.2.42", apk.host);
        assertEquals(53318, apk.port);
        assertEquals("123456", apk.pin);
        assertTrue(apk.apkOnly);

        assertNull(PcShare.parseQr(null));
        assertNull(PcShare.parseQr(""));
        assertNull(PcShare.parseQr("hello"));
        assertNull(PcShare.parseQr("https://example.com/?pin=123456"));
        assertNull(PcShare.parseQr("http://192.0.2.42:53318/?pin=12345"));
        assertNull(PcShare.parseQr("http://192.0.2.42:53318/other?pin=123456"));
        assertNull(PcShare.parseQr("scfare://share?host=192.0.2.42&port=99999&pin=123456"));
        assertNull(PcShare.parseQr("scfare://share?host=192.0.2.42&port=0&pin=123456"));
        assertNull(PcShare.parseQr("http://192.0.2.42:53318/?pin=%ZZ"));
    }
}
