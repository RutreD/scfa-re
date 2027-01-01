package dev.draiget.scfare;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;
import java.util.Locale;

/**
 * Sliding-window transfer speed and smoothed, quantized ETA estimator with formatting helpers for setup UI and
 * background notifications.
 */
final class TransferStats {
    static final long WINDOW_MS = 5_000L;
    static final long MIN_SPAN_MS = 1_000L;
    static final long ETA_MIN_ELAPSED_MS = 2_000L;
    static final long ETA_UPDATE_INTERVAL_MS = 1_500L;
    private static final long EMA_INTERVAL_MS = 1_000L;
    private static final double EMA_ALPHA = 0.15;

    private static final class Sample {
        final long timeMs;
        final long bytes;

        Sample(long timeMs, long bytes) {
            this.timeMs = timeMs;
            this.bytes = bytes;
        }
    }

    private final Deque<Sample> samples = new ArrayDeque<>();
    private long lastBytes = -1;
    private long startTimeMs = -1;
    private long startBytes = -1;
    private double emaBps = -1;
    private long lastEmaTimeMs = -1;
    private long lastShownEta = -1;
    private long lastEtaUpdateMs = -1;

    synchronized void record(long nowMs, long bytes) {
        if (bytes < lastBytes) {
            return;
        }
        if (startTimeMs < 0) {
            startTimeMs = nowMs;
            startBytes = bytes;
        }
        lastBytes = bytes;
        if (!samples.isEmpty() && samples.peekLast().timeMs == nowMs) {
            samples.pollLast();
        }
        samples.addLast(new Sample(nowMs, bytes));
        prune(nowMs);
    }

    synchronized double bytesPerSecond(long nowMs) {
        prune(nowMs);
        Sample oldest = samples.peekFirst();
        Sample latest = samples.peekLast();
        if (oldest == null || latest == null) {
            return -1;
        }
        long spanMs = latest.timeMs - oldest.timeMs;
        long deltaBytes = latest.bytes - oldest.bytes;
        if (spanMs < MIN_SPAN_MS || deltaBytes <= 0) {
            return -1;
        }
        return (deltaBytes * 1000.0) / spanMs;
    }

    synchronized long etaSeconds(long nowMs, long bytes, long total) {
        if (total <= 0 || bytes >= total) {
            return -1;
        }
        if (startTimeMs < 0 || nowMs - startTimeMs < ETA_MIN_ELAPSED_MS) {
            return -1;
        }
        double windowBps = bytesPerSecond(nowMs);
        double overallBps = (bytes > startBytes && nowMs > startTimeMs)
            ? ((bytes - startBytes) * 1000.0 / (nowMs - startTimeMs))
            : -1;
        if (windowBps > 0) {
            if (emaBps <= 0) {
                emaBps = windowBps;
                lastEmaTimeMs = nowMs;
            } else if (nowMs - lastEmaTimeMs >= EMA_INTERVAL_MS) {
                emaBps = EMA_ALPHA * windowBps + (1.0 - EMA_ALPHA) * emaBps;
                lastEmaTimeMs = nowMs;
            }
        }
        double effectiveBps;
        if (emaBps > 0 && overallBps > 0) {
            effectiveBps = 0.7 * emaBps + 0.3 * overallBps;
        } else if (emaBps > 0) {
            effectiveBps = emaBps;
        } else if (overallBps > 0) {
            effectiveBps = overallBps;
        } else {
            return -1;
        }
        if (lastShownEta > 0 && nowMs - lastEtaUpdateMs < ETA_UPDATE_INTERVAL_MS) {
            return lastShownEta;
        }
        long raw = Math.max(1L, Math.round((total - bytes) / effectiveBps));
        long quantized = quantizeEta(raw);
        lastShownEta = quantized;
        lastEtaUpdateMs = nowMs;
        return quantized;
    }

    static long quantizeEta(long seconds) {
        if (seconds >= 600) {
            return Math.max(600L, ((seconds + 30) / 60) * 60);
        }
        if (seconds >= 120) {
            return ((seconds + 7) / 15) * 15;
        }
        if (seconds >= 30) {
            return ((seconds + 2) / 5) * 5;
        }
        return Math.max(1L, seconds);
    }

    private void prune(long nowMs) {
        long cutoff = nowMs - WINDOW_MS;
        while (samples.size() > 2 && samples.peekFirst().timeMs < cutoff) {
            Sample first = samples.pollFirst();
            if (samples.peekLast().timeMs - samples.peekFirst().timeMs < MIN_SPAN_MS) {
                samples.addFirst(first);
                break;
            }
        }
    }

    static String formatSpeed(double bps) {
        if (bps >= 1024.0 * 1024.0) {
            return String.format(Locale.US, "%.1f MB/s", bps / (1024.0 * 1024.0));
        }
        if (bps >= 1024.0) {
            return String.format(Locale.US, "%.0f KB/s", bps / 1024.0);
        }
        return String.format(Locale.US, "%d B/s", Math.max(0L, Math.round(bps)));
    }

    static String formatEta(long seconds) {
        if (seconds < 60) {
            return String.format(Locale.US, "%ds", Math.max(0L, seconds));
        }
        if (seconds >= 600 && seconds < 3600 && seconds % 60 == 0) {
            return String.format(Locale.US, "%dm", seconds / 60);
        }
        if (seconds < 3600) {
            return String.format(Locale.US, "%dm %02ds", seconds / 60, seconds % 60);
        }
        long hours = seconds / 3600;
        long minutes = (seconds % 3600) / 60;
        return String.format(Locale.US, "%dh %02dm", hours, minutes);
    }

    static String formatBytes(long bytes) {
        if (bytes >= 1024L * 1024L * 1024L) {
            return String.format(Locale.US, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
        }
        if (bytes >= 10L * 1024L * 1024L) {
            return String.format(Locale.US, "%.0f MB", bytes / (1024.0 * 1024.0));
        }
        if (bytes >= 1024L * 1024L) {
            return String.format(Locale.US, "%.1f MB", bytes / (1024.0 * 1024.0));
        }
        if (bytes >= 1024L) {
            return String.format(Locale.US, "%d KB", bytes / 1024L);
        }
        return Math.max(0L, bytes) + " B";
    }

    static String formatProgress(long bytes, long total, double bps, long etaSeconds) {
        List<String> parts = new ArrayList<>(3);
        if (total > 0) {
            long shown = Math.min(Math.max(0L, bytes), total);
            parts.add(formatBytes(shown) + " / " + formatBytes(total));
        } else if (bytes > 0) {
            parts.add(formatBytes(bytes));
        }
        if (bps > 0) {
            parts.add(formatSpeed(bps));
        }
        if (etaSeconds > 0) {
            parts.add("~" + formatEta(etaSeconds));
        }
        return String.join(" \u00B7 ", parts);
    }
}
