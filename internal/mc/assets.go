package mc

import (
	"encoding/json"
	"errors"
	"fmt"
	"strings"
)

// AssetIndex is the assets/indexes/<id>.json document.
type AssetIndex struct {
	Objects map[string]AssetObject `json:"objects"`
	Virtual bool                   `json:"virtual,omitempty"`
	MapTo   string                 `json:"map_to_resources,omitempty"`
}

// AssetObject is one entry of an asset index.
type AssetObject struct {
	Hash string `json:"hash"`
	Size int64  `json:"size"`
}

// ParseAssetIndex decodes an asset index document.
func ParseAssetIndex(data []byte) (*AssetIndex, error) {
	if len(strings.TrimSpace(string(data))) == 0 {
		return nil, errors.New("asset index is empty")
	}
	var index AssetIndex
	if err := json.Unmarshal(data, &index); err != nil {
		return nil, fmt.Errorf("asset index is not valid JSON: %w", err)
	}
	if index.Objects == nil {
		index.Objects = map[string]AssetObject{}
	}
	return &index, nil
}

// Valid checks that a hash looks like the SHA-1 asset names are.
func (o AssetObject) Valid() bool {
	h := strings.TrimSpace(o.Hash)
	if len(h) < 32 || len(h) > 40 {
		return false
	}
	for _, r := range h {
		if !((r >= '0' && r <= '9') || (r >= 'a' && r <= 'f')) {
			return false
		}
	}
	return true
}
