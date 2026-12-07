package org.openscbw.android;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * The handful of {@code java.nio.file} operations the app relies on.
 *
 * <p>{@code java.nio.file} only exists from Android 8.0 (API 26), so the old-code
 * paths use these helpers instead. They are deliberately small: an atomic move in
 * the original code is "rename and, when the platform refuses, copy then delete",
 * which is exactly what {@link #rename} does through {@link File#renameTo}.
 */
final class FilesCompat {
    private FilesCompat() {}

    /** True when {@code file} itself (not a parent directory) is a symbolic link. */
    static boolean isSymbolicLink(File file) {
        try {
            File parent = file.getAbsoluteFile().getParentFile();
            if (parent == null) return false;
            String resolved = new File(parent.getCanonicalFile(), file.getName()).getCanonicalPath();
            return !resolved.equals(file.getCanonicalPath());
        } catch (IOException ignored) {
            return false;
        }
    }

    /** Path-prefix test with whole path components, like {@code Path.startsWith}. */
    static boolean startsWith(File path, File prefix) {
        String p = path.getPath(), q = prefix.getPath();
        int n = q.length();
        if (n > p.length() || !p.regionMatches(0, q, 0, n)) return false;
        return p.length() == n || p.charAt(n) == File.separatorChar;
    }

    /** Relative path with '/' separators, like {@code Path.relativize}. */
    static String relativize(File base, File file) {
        String b = base.getPath(), f = file.getPath();
        if (f.equals(b)) return "";
        if (f.startsWith(b + File.separator)) {
            return f.substring(b.length() + 1).replace(File.separatorChar, '/');
        }
        // The callers only relativize files that live below the base directory.
        // Keeping the absolute path here would be wrong, so fall back to the name.
        String name = file.getName();
        String parent = file.getParent();
        if (parent == null) return name;
        return new File(parent).getName() + "/" + name;
    }

    /** Atomic when the filesystem allows a rename, otherwise copy and delete. */
    static void moveAtomic(File from, File to) throws IOException {
        rename(from, to, true);
    }

    /** Move that replaces an existing destination. */
    static void move(File from, File to) throws IOException {
        rename(from, to, true);
    }

    /** Move that refuses to replace an existing destination. */
    static void moveNoReplace(File from, File to) throws IOException {
        rename(from, to, false);
    }

    private static void rename(File from, File to, boolean replace) throws IOException {
        if (!replace && to.exists()) throw new IOException("Destination already exists: " + to);
        File parent = to.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs() && !parent.isDirectory()) {
            throw new IOException("Cannot create directory: " + parent);
        }
        if (from.renameTo(to)) return;
        // Different mount points cannot be renamed across; fall back to a copy.
        copy(from, to, replace);
        if (!from.delete() && from.exists()) throw new IOException("Cannot delete: " + from);
    }

    static void copy(File from, File to, boolean replace) throws IOException {
        if (!replace && to.exists()) throw new IOException("Destination already exists: " + to);
        InputStream in = new FileInputStream(from);
        try {
            OutputStream out = new FileOutputStream(to);
            try {
                byte[] buffer = new byte[65536];
                int n;
                while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
            } finally {
                out.close();
            }
        } finally {
            in.close();
        }
    }

    static void delete(File file) throws IOException {
        if (!file.delete() && file.exists()) throw new IOException("Cannot delete: " + file);
    }

    static void write(File file, byte[] data) throws IOException {
        OutputStream out = new FileOutputStream(file);
        try {
            out.write(data);
        } finally {
            out.close();
        }
    }

    static byte[] readAllBytes(File file) throws IOException {
        InputStream in = new FileInputStream(file);
        try {
            ByteArrayOutputStream out = new ByteArrayOutputStream((int) Math.max(32, file.length()));
            byte[] buffer = new byte[65536];
            int n;
            while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
            return out.toByteArray();
        } finally {
            in.close();
        }
    }
}
