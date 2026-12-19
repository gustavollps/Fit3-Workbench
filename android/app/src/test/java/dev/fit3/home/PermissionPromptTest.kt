package dev.fit3.home

import dev.fit3.home.PermissionPrompt.Source
import org.junit.Assert.*
import org.junit.Test

class PermissionPromptTest {
    @Test fun firstPromptIsAlwaysDue() {
        assertTrue(PermissionPrompt.due(Source.REQUEST, 1_000, null))
        assertTrue(PermissionPrompt.due(Source.REPEAT, 1_000, null))
    }

    @Test fun aRepeatingCheckPromptsOnceUntilGranted() {
        // The GPS feed checks every second for as long as it runs: only the first check prompts.
        for (t in 1L..3_600L) assertFalse(PermissionPrompt.due(Source.REPEAT, t * 1_000, 0))
    }

    @Test fun aNewRequestPromptsAgainButDuplicatesFold() {
        assertFalse(PermissionPrompt.due(Source.REQUEST, PermissionPrompt.REQUEST_GAP_MS - 1, 0))
        assertTrue(PermissionPrompt.due(Source.REQUEST, PermissionPrompt.REQUEST_GAP_MS, 0))
    }
}
