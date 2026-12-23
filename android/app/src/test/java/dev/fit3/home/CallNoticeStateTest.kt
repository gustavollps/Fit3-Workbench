package dev.fit3.home

import dev.fit3.home.CallNoticeState.Action.Cancel
import dev.fit3.home.CallNoticeState.Action.None
import dev.fit3.home.CallNoticeState.Action.Post
import org.junit.Assert.assertEquals
import org.junit.Test

class CallNoticeStateTest {
    private val s = CallNoticeState()

    @Test fun postsOnceAndIgnoresUpdatesWithTheSameName() {
        assertEquals(Post("Alice"), s.incoming("a", "Alice"))
        assertEquals(None, s.incoming("a", "Alice"))
        assertEquals(Post("Alice B"), s.incoming("a", "Alice B"))
    }

    @Test fun noNameNoNotice() {
        assertEquals(None, s.incoming("a", null))
        assertEquals(None, s.ended("a"))
        s.incoming("a", "Alice")
        assertEquals(None, s.incoming("a", null))
        assertEquals(Cancel, s.ended("a"))
    }

    @Test fun cancelsOnlyForTheShownCall() {
        s.incoming("a", "Alice")
        assertEquals(None, s.ended("other"))
        assertEquals(Cancel, s.ended("a"))
        assertEquals(None, s.ended("a"))
    }

    @Test fun aSecondCallReplacesTheFirst() {
        s.incoming("a", "Alice")
        assertEquals(Post("Bob"), s.incoming("b", "Bob"))
        assertEquals(None, s.ended("a"))
        assertEquals(Cancel, s.ended("b"))
    }

    @Test fun neverRepostsAfterDismissalUntilTheCallEnds() {
        s.incoming("a", "Alice")
        s.dismissed()
        assertEquals(None, s.incoming("a", "Alice"))
        assertEquals(None, s.incoming("a", "Alice B"))
        assertEquals(None, s.reset())
        assertEquals(None, s.incoming("a", "Alice"))
        assertEquals(None, s.ended("a"))
        assertEquals(Post("Alice"), s.incoming("a", "Alice"))
    }

    @Test fun resetCancelsAndALaterCallPostsAgain() {
        s.incoming("a", "Alice")
        assertEquals(Cancel, s.reset())
        assertEquals(None, s.reset())
        assertEquals(Post("Alice"), s.incoming("a", "Alice"))
    }

    @Test fun reconnectForgetsDismissalsOfCallsThatEnded() {
        s.incoming("a", "Alice")
        s.dismissed()
        s.reset()
        s.retain(emptySet())
        assertEquals(Post("Alice"), s.incoming("a", "Alice"))
    }
}
