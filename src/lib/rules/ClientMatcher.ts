class ClientMatcher {
    private readonly regex: RegExp;

    constructor(regex: RegExp) {
        // recompile through the safety checks so a native rule regex cannot backtrack catastrophically either
        this.regex = RustRegex.compileJs(regex.source, regex.flags);
    }

    private test(text: string) {
        if (!RustRegex.isSafeText(text)) {
            return false;
        }
        try {
            return this.regex.test(text);
        } catch (error: any) {
            log("window rule regex failed:", error);
            return false;
        }
    }

    public matches(kwinClient: KwinClient) {
        const safe = (text: unknown) => typeof text !== "string" || RustRegex.isSafeText(text);
        if (!safe(kwinClient.resourceClass) || !safe(kwinClient.resourceName) || !safe(kwinClient.caption)) {
            return false;
        }
        // a rule's class matches the window's resourceClass or its resourceName
        return this.test(ClientMatcher.getClientString(kwinClient)) ||
            this.test(ClientMatcher.getRuleString(kwinClient.resourceName, kwinClient.caption));
    }

    public static getClientString(kwinClient: KwinClient) {
        return ClientMatcher.getRuleString(kwinClient.resourceClass, kwinClient.caption);
    }

    public static getRuleString(ruleClass: string, ruleCaption: string) {
        return ruleClass + "\0" + ruleCaption;
    }
}
