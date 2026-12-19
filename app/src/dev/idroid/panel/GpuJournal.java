// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.TreeMap;

/** One page shared with metal2vulkan's submit::journal, plus the previous boot. */
final class GpuJournal {
    private static final int SIZE = 4096;
    private static final String TRACE = "gpu/submit.trace";
    private static final String OLD = "gpu/submit.previous.trace";

    static void prepare(File home) throws IOException {
        File current = new File(home, TRACE);
        // Never truncate an inode the driver process might still have mapped.
        if (current.exists() && !current.renameTo(new File(home, OLD)))
            throw new IOException("Cannot rotate GPU trace");
        if (!current.createNewFile()) throw new IOException("Cannot create GPU trace");
        try (RandomAccessFile file = new RandomAccessFile(current, "rw")) {
            file.setLength(SIZE);
        }
    }

    static String read(File home, boolean previous) {
        File path = new File(home, previous ? OLD : TRACE);
        if (!path.isFile()) return "";
        ByteBuffer data = ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN);
        try (RandomAccessFile file = new RandomAccessFile(path, "r")) {
            file.readFully(data.array());
        } catch (IOException e) {
            return "GPU trace unavailable\n";
        }
        TreeMap<Long, String> rows = new TreeMap<>();
        while (data.hasRemaining()) {
            long seq = data.getLong(), start = data.getLong(), guest = data.getLong();
            long waits = data.getLong(), signals = data.getLong(), progress = data.getLong();
            long shape = data.getLong(), end = data.getLong();
            if (seq <= 0 || start <= 0) continue;
            String result = end == 0 ? "pending" : end < 0 ? "VkResult=" + end : "ns=" + (end - start);
            rows.put(seq, seq + " " + start + " " + guest + " " + waits + " " + signals + " "
                    + progress + " " + (shape >>> 32) + " " + (shape & 0xffffffffL) + " " + result);
        }
        StringBuilder text = new StringBuilder("submit monotonic_ns guest waits signals progress batches commands result\n");
        for (String row : rows.values()) text.append(row).append('\n');
        return text.toString();
    }

    private GpuJournal() {}
}
