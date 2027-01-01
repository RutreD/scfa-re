package dev.draiget.scfare;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

public class TransferStatsTest {
    @Test
    public void speedAndEtaWaitForMinimumSpan() {
        TransferStats stats = new TransferStats();
        stats.record(1000, 0);
        stats.record(1500, 1024 * 1024);
        assertEquals(-1.0, stats.bytesPerSecond(1500), 0.001);
        assertEquals(-1L, stats.etaSeconds(1500, 1024 * 1024, 10 * 1024 * 1024));
    }

    @Test
    public void steadyTransferAndSlidingWindow() {
        TransferStats stats = new TransferStats();
        long mb = 1024L * 1024L;
        stats.record(0, 0);
        stats.record(2000, 4 * mb);
        assertEquals(2.0 * mb, stats.bytesPerSecond(2000), 100.0);
        assertEquals(3L, stats.etaSeconds(2000, 4 * mb, 10 * mb));

        // After 6s the window should follow the newer 1 MB/s rate instead of the old 2 MB/s rate.
        stats.record(3000, 5 * mb);
        stats.record(4000, 6 * mb);
        stats.record(5000, 7 * mb);
        stats.record(6000, 8 * mb);
        stats.record(7000, 9 * mb);
        stats.record(8000, 10 * mb);
        double bps = stats.bytesPerSecond(8000);
        assertTrue("expected ~1 MB/s, got " + bps, Math.abs(bps - mb) < 100.0);
        assertEquals(-1L, stats.etaSeconds(8000, 10 * mb, 10 * mb));
        assertEquals(-1L, stats.etaSeconds(8000, 10 * mb, -1));
    }

    @Test
    public void ignoresNonIncreasingBytes() {
        TransferStats stats = new TransferStats();
        stats.record(0, 5000);
        stats.record(1000, 4000);
        stats.record(2000, 9000);
        assertEquals(2000.0, stats.bytesPerSecond(2000), 0.1);
    }

    @Test
    public void formatSpeedAndEtaAndDetails() {
        assertEquals("512 B/s", TransferStats.formatSpeed(512));
        assertEquals("450 KB/s", TransferStats.formatSpeed(450 * 1024));
        assertEquals("12.5 MB/s", TransferStats.formatSpeed(12.5 * 1024 * 1024));

        assertEquals("45s", TransferStats.formatEta(45));
        assertEquals("2m 05s", TransferStats.formatEta(125));
        assertEquals("1h 05m", TransferStats.formatEta(3900));

        long mb = 1024L * 1024L;
        assertEquals("250 MB", TransferStats.formatBytes(250 * mb));
        assertEquals("4.5 MB", TransferStats.formatBytes((long) (4.5 * mb)));
        assertEquals("2.50 GB", TransferStats.formatBytes((long) (2.5 * 1024 * mb)));
        assertEquals("512 KB", TransferStats.formatBytes(512 * 1024L));
        assertEquals("250 MB / 789 MB \u00B7 18.4 MB/s \u00B7 ~30s",
            TransferStats.formatProgress(250 * mb, 789 * mb, 18.4 * mb, 30));
    }

    @Test
    public void etaIsSmoothedAndQuantized() {
        assertEquals(600L, TransferStats.quantizeEta(602));
        assertEquals(660L, TransferStats.quantizeEta(631));
        assertEquals("10m", TransferStats.formatEta(600));
        assertEquals(120L, TransferStats.quantizeEta(126));
        assertEquals(135L, TransferStats.quantizeEta(130));
        assertEquals(30L, TransferStats.quantizeEta(32));
        assertEquals(35L, TransferStats.quantizeEta(33));
        assertEquals(14L, TransferStats.quantizeEta(14));

        TransferStats stats = new TransferStats();
        long mb = 1024L * 1024L;
        long total = 1000L * mb;
        long bytes = 0;
        for (int s = 0; s <= 10; s++) {
            stats.record(s * 1000L, bytes);
            bytes += 10 * mb;
        }
        // Baseline rate is 10 MB/s with ~900 MB left -> ~90s.
        long steady = stats.etaSeconds(10_000L, 100 * mb, total);
        assertEquals(90L, steady);

        // Within 1.5s throttle interval, ETA holds its previous value even if bytes stall.
        assertEquals(steady, stats.etaSeconds(10_500L, 100 * mb, total));

        // After a brief sharp drop (1 MB/s over the latest 5s), smoothed ETA must not spike 10x (~900s).
        stats.record(11_000L, 101 * mb);
        stats.record(12_000L, 102 * mb);
        stats.record(13_000L, 103 * mb);
        stats.record(14_000L, 104 * mb);
        stats.record(15_000L, 105 * mb);
        long afterDrop = stats.etaSeconds(15_000L, 105 * mb, total);
        assertTrue("expected smoothed ETA << 300s, got " + afterDrop, afterDrop > 0 && afterDrop < 300L);
    }
}
