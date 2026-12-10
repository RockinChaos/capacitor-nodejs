package io.github.rockinchaos.capacitor.nodejs;

import static org.junit.Assert.assertEquals;

import java.io.File;
import org.junit.Test;

public class FileOperationsTest {

    @Test
    public void combinesPathSegments() {
        assertEquals(new File(new File("first"), "second").getPath(), FileOperations.CombinePath("first", "second"));
    }

    @Test
    public void combinesOnlyNonEmptyEnvironmentPaths() {
        assertEquals("first" + File.pathSeparator + "second", FileOperations.CombineEnv("first", "", null, "second"));
    }
}
