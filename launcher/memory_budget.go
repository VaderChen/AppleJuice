package main

// 配額只限制實際提交量，不預先配置；遊戲以 GlobalMemoryStatusEx 查到的就是這個值，
// 太小會被判定記憶體不足。64 位元程序比照沒有分頁檔的 Windows，以宿主實體記憶體為限，
// 並受引擎支援的容量約束；32 位元以整個 4 GiB 位址空間為限。
func processMemoryLimitMiB(architecture string, physical uint64) uint64 {
	maximum := uint64(65536)
	if architecture == "x86" {
		maximum = 4096
	}
	if physical == 0 {
		return 2048
	}
	return max(uint64(64), min(maximum, physical/(1024*1024)))
}
