class PinManager {
    private readonly pinnedClients: Set<KwinClient>;

    constructor() {
        this.pinnedClients = new Set();
    }

    public addClient(kwinClient: KwinClient) {
        this.pinnedClients.add(kwinClient);
    }

    public removeClient(kwinClient: KwinClient) {
        this.pinnedClients.delete(kwinClient);
    }

    public getAvailableSpace(kwinDesktop: KwinDesktop, screen: QmlRect) {
        const baseLot = new PinManager.Lot(screen.y, rectBottom(screen), screen.x, rectRight(screen));
        let lots = [baseLot];
        for (const client of this.pinnedClients) {
            if (!Clients.isOnVirtualDesktop(client, kwinDesktop) || client.minimized) {
                continue;
            }

            const newLots: PinManager.Lot[] = [];
            for (const lot of lots) {
                lot.split(newLots, roundQtRect(client.frameGeometry));
            }
            lots = newLots;
        }

        let largestLot: PinManager.Lot | null = null;
        let largestArea = 0;
        for (const lot of lots) {
            const area = lot.area();
            if (area > largestArea) {
                largestArea = area;
                largestLot = lot;
            }
        }
        // every part of the work area is covered by pinned windows: there is no room for a tiled column
        return largestLot ?? new PinManager.Lot(screen.y, screen.y, screen.x, screen.x);
    }
}

namespace PinManager {
    export class Lot {
        private static readonly minWidth = 200;
        private static readonly minHeight = 200;

        constructor(
            public readonly top: number,
            public readonly bottom: number,
            public readonly left: number,
            public readonly right: number,
        ) {}

        public split(destLots: Lot[], obstacle: QmlRect) {
            if (!this.contains(obstacle)) {
                // don't split
                destLots.push(this);
                return;
            }

            // Clip the obstacle to this lot and partition the lot into disjoint rectangles around it: overlapping
            // leftovers would multiply with every further obstacle (up to 4^n lots).
            const obstacleLeft = Math.max(this.left, obstacle.x);
            const obstacleRight = Math.min(this.right, rectRight(obstacle));
            const obstacleTop = Math.max(this.top, obstacle.y);
            const obstacleBottom = Math.min(this.bottom, rectBottom(obstacle));
            const width = this.right - this.left;
            const sideHeight = obstacleBottom - obstacleTop;

            const push = (top: number, bottom: number, left: number, right: number) => {
                if (bottom - top >= Lot.minHeight && right - left >= Lot.minWidth) {
                    destLots.push(new Lot(top, bottom, left, right));
                }
            };
            push(this.top, obstacleTop, this.left, this.right);
            push(obstacleBottom, this.bottom, this.left, this.right);
            if (width >= Lot.minWidth && sideHeight >= Lot.minHeight) {
                push(obstacleTop, obstacleBottom, this.left, obstacleLeft);
                push(obstacleTop, obstacleBottom, obstacleRight, this.right);
            }
        }

        private contains(obstacle: QmlRect) {
            return rectRight(obstacle) > this.left && obstacle.x < this.right &&
                rectBottom(obstacle) > this.top && obstacle.y < this.bottom;
        }

        public area() {
            return (this.bottom - this.top) * (this.right - this.left);
        }
    }
}
