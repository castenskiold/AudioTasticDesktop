using AudioTastic.Core.Playback;
using AudioTastic.Core.Tests.Audio;
using AudioTastic.Data;
using AudioTastic.Data.Settings;
using Microsoft.Extensions.Logging.Abstractions;

namespace AudioTastic.Core.Tests.Playback;

/// <summary>
/// PB-07 (Anders, 19 Dec 2026): a file is open only while it plays. Pausing closes it and resuming opens it again
/// where it was; a file that is gone by then, or missing in the playlist, is skipped.
/// </summary>
public sealed class FileReleaseTests : IDisposable
{
    private readonly SyntheticFactory _factory = new();
    private readonly FakeAudioOutput _output = new();
    private readonly SettingsStore _settings;
    private readonly PlaybackEngine _engine;

    public FileReleaseTests()
    {
        var dir = Directory.CreateTempSubdirectory("audiotastic-release-").FullName;
        var paths = AppPaths.Resolve(new AppPathsContext(AppPathsContext.CurrentOs, dir, dir, null, null, [AppPaths.PortableSwitch])).EnsureCreated();
        _settings = new SettingsStore(paths);
        _engine = new PlaybackEngine([_factory], _output, _settings, NullLogger<PlaybackEngine>.Instance);
    }

    public void Dispose()
    {
        _engine.Dispose();
        _output.Dispose();
    }

    private static string Track(string name, double seconds = 5) => TempFiles.Touch(SyntheticFactory.PathFor(name, seconds: seconds));

    private static string MissingTrack(string name) => SyntheticFactory.PathFor(name, seconds: 5); // never created

    [Fact]
    public async Task Pausing_closes_the_file_and_resuming_opens_it_again_where_it_was()
    {
        var path = Track("pause");
        await _engine.OpenAsync([path]);
        await Wait.UntilAsync(() => _engine.Position > TimeSpan.FromSeconds(0.5));

        await _engine.PauseAsync();
        var first = _factory.Opened.Single();
        Assert.True(first.Disposed);
        Assert.False(_engine.IsDecoding(path)); // MD-01: tags can be written while paused
        var pausedAt = _engine.Position;
        Assert.True(pausedAt > TimeSpan.FromSeconds(0.4), $"paused at {pausedAt}");
        await Task.Delay(300, TestContext.Current.CancellationToken);
        Assert.Equal(pausedAt, _engine.Position); // the position holds while closed

        await _engine.PauseAsync(); // resume
        Assert.Equal(PlaybackState.Playing, _engine.State);
        var second = _factory.Opened[^1];
        Assert.NotSame(first, second);
        Assert.False(second.Disposed);
        Assert.True(_engine.IsDecoding(path));
        Assert.InRange((_engine.Position - pausedAt).TotalSeconds, -0.05, 0.5);
        await Wait.UntilAsync(() => _engine.Position > pausedAt + TimeSpan.FromSeconds(0.3));
    }

    [Fact]
    public async Task Seeking_while_paused_moves_where_the_file_opens_again()
    {
        await _engine.OpenAsync([Track("seek")]);
        await Wait.UntilAsync(() => _engine.Position > TimeSpan.FromSeconds(0.2));
        await _engine.PauseAsync();

        await _engine.SeekAsync(TimeSpan.FromSeconds(3));
        Assert.Equal(TimeSpan.FromSeconds(3), _engine.Position);

        await _engine.PlayAsync();
        Assert.InRange(_engine.Position.TotalSeconds, 2.95, 3.5);
        Assert.Equal(3 * 44_100, _factory.Opened[^1].FirstSeek);
    }

    [Fact]
    public async Task Stopping_closes_the_file()
    {
        await _engine.OpenAsync([Track("stop")]);
        await _engine.StopAsync();
        Assert.All(_factory.Opened, s => Assert.True(s.Disposed));
    }

    [Fact]
    public async Task A_file_deleted_while_paused_is_skipped_on_resume()
    {
        var gone = Track("gone");
        var next = Track("after");
        await _engine.OpenAsync([gone, next]);
        await _engine.PauseAsync();
        File.Delete(gone); // possible now that the paused file is closed

        await _engine.PlayAsync();
        Assert.Equal(next, _engine.CurrentEntry!.Path);
        Assert.Equal(PlaybackState.Playing, _engine.State);
    }

    [Fact]
    public async Task A_missing_file_in_the_playlist_is_skipped_when_the_track_before_ends()
    {
        var first = Track("first", seconds: 0.5);
        var last = Track("last");
        await _engine.OpenAsync([first, MissingTrack("missing"), last]);

        await Wait.UntilAsync(() => _engine.CurrentEntry?.Path == last, 10_000);
        Assert.Equal(PlaybackState.Playing, _engine.State);
    }
}
