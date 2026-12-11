--TEST--
vio_audio_play: the options argument is declared ?array = null, so an explicit null plays with the defaults
--EXTENSIONS--
vio
--ENV--
VIO_AUDIO_BACKEND=null
--FILE--
<?php
$samples = 4410;
$wav = "RIFF" . pack('V', 36 + $samples * 2) . "WAVEfmt " . pack('VvvVVvv', 16, 1, 1, 44100, 88200, 2, 16)
     . "data" . pack('V', $samples * 2) . str_repeat("\0\0", $samples);
$path = tempnam(sys_get_temp_dir(), 'vio') . '.wav';
file_put_contents($path, $wav);
$sound = vio_audio_load($path);
unlink($path);

foreach ([[], [null], [[]]] as $i => $args) {
    try {
        vio_audio_play($sound, ...$args);
        echo $i, ": ok\n";
        vio_audio_stop($sound);
    } catch (Throwable $e) {
        echo $i, ": ", get_class($e), ": ", $e->getMessage(), "\n";
    }
}
echo "DONE\n";
?>
--EXPECT--
0: ok
1: ok
2: ok
DONE
