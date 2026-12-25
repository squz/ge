// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.os;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.OutputStream;

/** A pipe in memory: what was written is kept, and a write after the reader closed fails. */
public class ParcelFileDescriptor implements java.io.Closeable {
    public static final class Pipe {
        public final ByteArrayOutputStream written = new ByteArrayOutputStream();
        public volatile boolean readClosed, writeClosed;
    }

    public static final java.util.List<Pipe> PIPES = new java.util.concurrent.CopyOnWriteArrayList<>();

    private final Pipe pipe;
    private final boolean reading;

    private ParcelFileDescriptor(Pipe pipe, boolean reading) {
        this.pipe = pipe;
        this.reading = reading;
    }

    public static ParcelFileDescriptor[] createPipe() throws IOException {
        Pipe pipe = new Pipe();
        PIPES.add(pipe);
        return new ParcelFileDescriptor[] {new ParcelFileDescriptor(pipe, true), new ParcelFileDescriptor(pipe, false)};
    }

    @Override public void close() throws IOException {
        if (reading) pipe.readClosed = true;
        else pipe.writeClosed = true;
    }

    public static class AutoCloseOutputStream extends OutputStream {
        private final Pipe pipe;

        public AutoCloseOutputStream(ParcelFileDescriptor fd) { pipe = fd.pipe; }

        @Override public void write(int b) throws IOException {
            if (pipe.readClosed) throw new IOException("broken pipe");
            pipe.written.write(b);
        }

        @Override public void close() { pipe.writeClosed = true; }
    }
}
