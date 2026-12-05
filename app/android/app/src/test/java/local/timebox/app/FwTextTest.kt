package local.timebox.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FwTextTest {
    private val img = "platform-v1-274-g1234abc"

    @Test fun noWarningForAnOlderMainBuild() {
        assertNull(FwText.warning("platform-v1-270-gabcdef0", img))
        assertNull(FwText.warning(img, img))
        assertNull(FwText.warning(null, img))
    }

    @Test fun warnsForATestBuildSuffix() {
        // suffixes with digits too (device 1, 2026-11-17: "-p25a" was "a build the app does not recognise")
        for (s in listOf("-dirty", "-p25a", "-dirty-ownhost", "-trialfail", "-ownhost-maint", "-s4wdiag-ownhost")) {
            val w = FwText.warning("platform-v1-270-gabcdef0$s", img)
            assertNotNull(s, w)
            assertTrue(w!!.contains("test build"))
        }
    }

    @Test fun theOwnControllerBuildIsNoTestBuild() {
        // plan 20 M8.3: -ownhost is the default build, with an image of either controller
        assertNull(FwText.warning("platform-v1-270-gabcdef0-ownhost", "platform-v1-274-g1234abc-ownhost"))
        assertNull(FwText.warning("platform-v1-270-gabcdef0-ownhost", img))
    }

    @Test fun notesAControllerChange() {
        val own = "platform-v1-274-g1234abc-ownhost"
        assertTrue(FwText.controllerNote("platform-v1-270-gabcdef0", own)!!.contains("to the custom one"))
        assertTrue(FwText.controllerNote("platform-v1-270-gabcdef0-ownhost", img)!!.contains("back to the stock"))
        assertTrue(FwText.controllerNote("platform-v1-270-gabcdef0-dirty", own)!!.contains("to the custom one"))
        assertNull(FwText.controllerNote("platform-v1-270-gabcdef0-ownhost", own))
        assertNull(FwText.controllerNote("platform-v1-270-gabcdef0-dirty-ownhost", own))
        assertNull(FwText.controllerNote("platform-v1-270-gabcdef0", img))
        assertNull(FwText.controllerNote(null, own))
        assertNull(FwText.controllerNote("custom", own))
    }

    @Test fun warnsForAHigherCommitCount() {
        val w = FwText.warning("platform-v1-280-gabcdef0", img)
        assertNotNull(w)
        assertTrue(w!!.contains("newer"))
    }

    @Test fun warnsForAnUnknownBuild() {
        assertNotNull(FwText.warning("custom", img))
    }

    @Test fun batteryRule() {
        assertNotNull(FwText.batteryRefusal(19, false))
        assertNull(FwText.batteryRefusal(19, true))
        assertNull(FwText.batteryRefusal(20, false))
        assertNull(FwText.batteryRefusal(null, false))
    }

    @Test fun progressTexts() {
        assertEquals("Writing sector 3 of 10", FwText.progress(FwProgress(FwPhase.WRITING, 2, 10)))
        assertEquals("Restarting", FwText.progress(FwProgress(FwPhase.RESTARTING)))
        assertEquals(0.5f, FwText.fraction(FwProgress(FwPhase.WRITING, 5, 10))!!, 0f)
        assertNull(FwText.fraction(FwProgress(FwPhase.ERASING, 1, 2)))
    }

    @Test fun checkText() {
        assertEquals("12 of 223 sectors would change.", FwText.check(FwCheck("b", Fw.SLOT_A, Fw.SLOT_B, false, 12, 3, 10)))
        assertTrue(FwText.check(FwCheck("b", Fw.SLOT_A, Fw.SLOT_B, true, 0, 0, 0)).startsWith("Nothing to write"))
    }

    @Test fun infoCarriesTheClassicAddress() {
        val r = Protocol.parseReply("@@INFO build=x slot=A trial=confirmed pct=50 autoconn=1 bd=02:00:00:01:21:10 name=TimeBox-Dev-2110")!!
        val i = Protocol.parseInfo(r)!!
        assertEquals("02:00:00:01:21:10", i.bd)
        assertEquals("AA:BB:CC:DD:EE:FF", Protocol.parseInfo(Protocol.parseReply("@@INFO build=x slot=A trial=none bd=aa:bb:cc:dd:ee:ff")!!)!!.bd)
        assertEquals("TimeBox-Dev-2110", i.name)
        assertEquals(true, i.autoConnect)
        assertNull(Protocol.parseInfo(Protocol.parseReply("@@INFO build=x slot=A trial=none")!!)!!.bd)
        assertNull(Protocol.parseInfo(Protocol.parseReply("@@INFO build=x bd=nonsense")!!)!!.bd)
    }
}
