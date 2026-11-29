package warning_cleanup_mock

import std.unittest.*
import std.unittest.testmacro.*
import std.unittest.mock.*
import std.unittest.mock.mockmacro.*

public interface ReadingSource {
    func read(): Int64
}
public class FixedReading <: ReadingSource {
    public func read(): Int64 { 17 }
}

@Test
class WarningCleanupMock {
    @TestCase
    func constructorArgumentsReachHandlers() {
        let configured = mock<ReadingSource>()
        @On(configured.read()).returns(37)
        @Assert(configured.read(), 37)

        let defaults = mock<ReadingSource>([ReturnsDefaults])
        @Assert(defaults.read(), 0)

        let original = FixedReading()
        let wrapped = spy(original)
        @Assert(wrapped.read(), 17)
    }
}
